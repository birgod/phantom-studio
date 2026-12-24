#include "network/PhOAuth2.hpp"

#include "core/PhBase64.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTls.hpp"

#include <algorithm>
#include <condition_variable>
#include <format>
#include <mutex>

#include <nlohmann/json.hpp>
#include <psa/crypto.h>

namespace {

using Json = nlohmann::json;

std::string base64Url(std::string_view bytes) {
  std::string out = phBase64Encode(bytes);
  std::ranges::replace(out, '+', '-');
  std::ranges::replace(out, '/', '_');
  while (!out.empty() && out.back() == '=')
    out.pop_back();
  return out;
}

std::string randomUrlText(size_t bytes) {
  std::string raw(bytes, '\0');
  if (!phTlsInitialize() ||
      psa_generate_random(reinterpret_cast<uint8_t *>(raw.data()),
                          raw.size()) != PSA_SUCCESS)
    return {};
  return base64Url(raw);
}

// "https://login.example.com:8443" -> "login.example.com:8443".
std::string hostOf(std::string base) {
  if (const size_t scheme = base.find("://"); scheme != std::string::npos)
    base.erase(0, scheme + 3);
  return base;
}

std::string joined(const std::vector<std::string> &words) {
  std::string out;
  for (const auto &word : words)
    out += (out.empty() ? "" : " ") + word;
  return out;
}

int64_t secondsIn(const Json &value) {
  if (value.is_number())
    return value.get<int64_t>();
  if (value.is_string()) {
    try {
      return std::stoll(value.get<std::string>());
    } catch (...) {
    }
  }
  return 0;
}

PhOAuth2Result request(const PhOAuth2Client &client, PhUrlFields fields) {
  PhOAuth2Result result;
  const auto [base, path] = phSplitUrl(client.tokenUrl);
  const std::string host = hostOf(base);
  if (client.tokenUrl.empty() || client.clientId.empty()) {
    result.error = "Give the client's id and its token URL.";
    result.refused = true;
    return result;
  }
  // The secrets would cross the network as they are.
  const std::string name = host.substr(0, host.rfind(':'));
  if (!base.starts_with("https://") &&
      !(base.starts_with("http://") &&
        (client.allowsPlainHttp || PhIpAddress::isLoopbackHost(name)))) {
    result.error = std::format("'{}' is not an https:// URL.", client.tokenUrl);
    result.refused = true;
    return result;
  }
  fields.emplace_back("client_id", client.clientId);
  if (!client.clientSecret.empty())
    fields.emplace_back("client_secret", client.clientSecret);

  PhHttpClient http(base);
  const int seconds = static_cast<int>(std::max<int64_t>(
      1, std::chrono::ceil<std::chrono::seconds>(client.timeout).count()));
  http.setConnectionTimeout(seconds);
  http.setReadTimeout(seconds);
  http.setFollowRedirects(false);
  http.setVerifyPeer(client.verifyPeer);
  if (!client.caCertPath.empty())
    http.setCaCertPath(client.caCertPath);
  const PhHttpClient::Response response =
      http.post(path, phFormEncode(fields), "application/x-www-form-urlencoded",
                {{"Accept", "application/json"}});
  if (response.status == 0) {
    result.error =
        std::format("{} did not answer ({}).", host,
                    response.error.empty() ? "no connection" : response.error);
    result.temporary = true;
    return result;
  }
  const Json body = Json::parse(response.body, nullptr, false);
  if (response.ok() && body.is_object() && body.contains("access_token") &&
      body["access_token"].is_string()) {
    result.ok = true;
    result.token.accessToken = body["access_token"].get<std::string>();
    if (body.contains("refresh_token") && body["refresh_token"].is_string())
      result.token.refreshToken = body["refresh_token"].get<std::string>();
    if (body.contains("scope") && body["scope"].is_string())
      result.token.scope = body["scope"].get<std::string>();
    if (const int64_t in =
            body.contains("expires_in") ? secondsIn(body["expires_in"]) : 0;
        in > 0)
      result.token.expiresAt =
          std::chrono::system_clock::now() + std::chrono::seconds(in);
    return result;
  }
  std::string code, description;
  if (body.is_object()) {
    if (body.contains("error") && body["error"].is_string())
      code = body["error"].get<std::string>();
    if (body.contains("error_description") &&
        body["error_description"].is_string())
      description = body["error_description"].get<std::string>();
  }
  result.temporary = response.status == 408 || response.status == 429 ||
                     response.status >= 500 ||
                     code == "temporarily_unavailable";
  result.refused = !result.temporary;
  if (code.empty())
    result.error = std::format("{} answered {}.", host, response.status);
  else if (description.empty())
    result.error = std::format("{} refused it: {}.", host, code);
  else
    result.error =
        std::format("{} refused it: {} ({}).", host, code, description);
  return result;
}

constexpr const char *kPage =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>{}</title>"
    "</head><body style=\"font-family:sans-serif;margin:3em\"><h2>{}</h2>"
    "<p>{}</p></body></html>";

} // namespace

bool PhOAuth2Token::expiresWithin(std::chrono::seconds margin) const {
  return expiresAt != std::chrono::system_clock::time_point{} &&
         std::chrono::system_clock::now() + margin >= expiresAt;
}

PhOAuth2Result phOAuth2Refresh(const PhOAuth2Client &client,
                               const std::string &refreshToken) {
  PhUrlFields fields = {{"grant_type", "refresh_token"},
                        {"refresh_token", refreshToken}};
  if (!client.scopes.empty())
    fields.emplace_back("scope", joined(client.scopes));
  return request(client, std::move(fields));
}

PhOAuth2Result phOAuth2ClientCredentials(const PhOAuth2Client &client) {
  PhUrlFields fields = {{"grant_type", "client_credentials"}};
  if (!client.scopes.empty())
    fields.emplace_back("scope", joined(client.scopes));
  return request(client, std::move(fields));
}

PhOAuth2Result phOAuth2ExchangeCode(const PhOAuth2Client &client,
                                    const std::string &code,
                                    const std::string &verifier,
                                    const std::string &redirectUri) {
  return request(client, {{"grant_type", "authorization_code"},
                          {"code", code},
                          {"code_verifier", verifier},
                          {"redirect_uri", redirectUri}});
}

std::string phXOAuth2(const std::string &user, const std::string &accessToken) {
  return phBase64Encode("user=" + user + "\x01" + "auth=Bearer " + accessToken +
                        "\x01\x01");
}

std::string phOAuth2Verifier() { return randomUrlText(32); }

std::string phOAuth2Challenge(const std::string &verifier) {
  uint8_t digest[32] = {};
  size_t length = 0;
  if (!phTlsInitialize() ||
      psa_hash_compute(
          PSA_ALG_SHA_256, reinterpret_cast<const uint8_t *>(verifier.data()),
          verifier.size(), digest, sizeof(digest), &length) != PSA_SUCCESS)
    return {};
  return base64Url(
      std::string_view(reinterpret_cast<const char *>(digest), length));
}

struct PhOAuth2Consent::Impl {
  std::mutex mutex;
  std::condition_variable answered;
  PhOAuth2Client client;
  std::string verifier;
  std::string state;
  std::string redirectUri;
  PhHttpRouter::Route route = 0;
  bool came = false;
  bool cancelled = false;
  std::string code;
  std::string error;

  void stopListening() {
    PhHttpRouter::Route ending;
    {
      std::lock_guard lock(mutex);
      ending = std::exchange(route, 0);
    }
    // Not under the lock: removing waits for the handler, which takes it.
    if (ending != 0)
      PhHttpRouter::shared().remove(ending);
  }

  void serve(const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
    std::lock_guard lock(mutex);
    if (came || request.param("state") != state) {
      // Not this sign-in's: another tab, or something guessing.
      reply.set(400,
                std::format(kPage, "Not this sign-in", "Not this sign-in",
                            "Start the sign-in again from the app."),
                "text/html; charset=utf-8");
      return;
    }
    came = true;
    if (const std::string why = request.param("error"); !why.empty()) {
      const std::string description = request.param("error_description");
      error = why == "access_denied"
                  ? std::string("The sign-in was declined in the browser.")
                  : std::format("The provider said {}{}.", why,
                                description.empty() ? ""
                                                    : " (" + description + ")");
      reply.set(200,
                std::format(kPage, "Not signed in", "Not signed in",
                            "The app says why. You can close this tab."),
                "text/html; charset=utf-8");
    } else {
      code = request.param("code");
      if (code.empty())
        error = "The browser came back without a code.";
      reply.set(200,
                std::format(kPage, "Signed in", "Signed in",
                            "You can close this tab and go back to the app."),
                "text/html; charset=utf-8");
    }
    answered.notify_all();
  }
};

PhOAuth2Consent::PhOAuth2Consent() : _impl(std::make_shared<Impl>()) {}

PhOAuth2Consent::~PhOAuth2Consent() {
  cancel();
  _impl->stopListening();
}

std::string PhOAuth2Consent::start(const PhOAuth2Client &app,
                                   std::string &why) {
  _impl->stopListening();
  PhOAuth2Client client = app;
  if (client.authorizeUrl.empty() ||
      (client.clientId.empty() && !client.isRedirectItsId)) {
    why = "Give the client's id and its authorize URL.";
    return {};
  }
  const std::string verifier = phOAuth2Verifier();
  const std::string state = randomUrlText(16);
  if (verifier.empty() || state.empty()) {
    why = "No random numbers for the sign-in.";
    return {};
  }
  // The handler holds the state, not this object: it may outlive a call.
  std::weak_ptr<Impl> weak = _impl;
  const PhHttpRouter::Route route = PhHttpRouter::shared().add(
      PhEndpoint(PhIpAddress::loopback(), 0), "/", {"GET"},
      [weak](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        if (const auto impl = weak.lock())
          impl->serve(request, reply);
      },
      why);
  if (route == 0)
    return {};
  const std::string redirectUri = std::format(
      "http://{}:{}/", client.redirectHost, PhHttpRouter::shared().port(route));
  if (client.isRedirectItsId)
    client.clientId = redirectUri;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->client = client;
    _impl->verifier = verifier;
    _impl->state = state;
    _impl->redirectUri = redirectUri;
    _impl->route = route;
    _impl->came = false;
    _impl->cancelled = false;
    _impl->code.clear();
    _impl->error.clear();
  }

  PhUrlFields fields = {{"response_type", "code"},
                        {"client_id", client.clientId},
                        {"redirect_uri", redirectUri},
                        {"state", state},
                        {"code_challenge", phOAuth2Challenge(verifier)},
                        {"code_challenge_method", "S256"}};
  if (!client.scopes.empty())
    fields.emplace_back("scope", joined(client.scopes));
  for (const auto &field : client.authorizeFields)
    fields.push_back(field);
  return client.authorizeUrl +
         (client.authorizeUrl.find('?') == std::string::npos ? "?" : "&") +
         phFormEncode(fields);
}

PhOAuth2Result PhOAuth2Consent::wait(std::chrono::milliseconds wait) {
  PhOAuth2Result result;
  PhOAuth2Client client;
  std::string code, verifier, redirectUri;
  {
    std::unique_lock lock(_impl->mutex);
    if (_impl->route == 0 && !_impl->came) {
      result.error = "No sign-in was started.";
      return result;
    }
    _impl->answered.wait_for(lock, wait,
                             [&] { return _impl->came || _impl->cancelled; });
    if (_impl->cancelled && !_impl->came)
      result.error = "The sign-in was cancelled.";
    else if (!_impl->came)
      result.error = std::format(
          "The browser did not come back within {} minutes.",
          std::chrono::duration_cast<std::chrono::minutes>(wait).count());
    else if (!_impl->error.empty())
      result.error = _impl->error;
    client = _impl->client;
    code = _impl->code;
    verifier = _impl->verifier;
    redirectUri = _impl->redirectUri;
  }
  _impl->stopListening();
  if (!result.error.empty())
    return result;
  return phOAuth2ExchangeCode(client, code, verifier, redirectUri);
}

void PhOAuth2Consent::cancel() {
  std::lock_guard lock(_impl->mutex);
  _impl->cancelled = true;
  _impl->answered.notify_all();
}

std::string PhOAuth2Consent::redirectUri() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->redirectUri;
}
