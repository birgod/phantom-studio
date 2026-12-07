#include "PhAxisClient.hpp"

#include <core/PhString.hpp>
#include <serialization/PhArchive.hpp>

#include <random>

namespace {

// A request VAPIX answers at once and only to a user: where the challenge is
// had before a stream.
constexpr const char *kChallengePath = "/axis-cgi/usergroup.cgi";

std::string randomHex(int bytes) {
  static thread_local std::mt19937_64 random{std::random_device{}()};
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  for (int i = 0; i < bytes; ++i) {
    const auto v = static_cast<unsigned>(random() & 0xff);
    out += kDigits[v >> 4];
    out += kDigits[v & 15];
  }
  return out;
}

std::string headerOf(const PhHttpClient::Response &response,
                     const std::string &name) {
  const std::string want = PhString::toLower(name);
  for (const auto &[key, value] : response.headers)
    if (PhString::toLower(key) == want)
      return value;
  return {};
}

} // namespace

PhAxisClient::PhAxisClient(const std::string &host, int port, std::string user,
                           std::string password)
    : _http("http://" + host + ":" + std::to_string(port)),
      _user(std::move(user)), _password(std::move(password)) {
  _http.setFollowRedirects(false);
  setTimeouts(3, 5);
}

void PhAxisClient::setTimeouts(int connectSeconds, int readSeconds) {
  _http.setConnectionTimeout(connectSeconds);
  _http.setReadTimeout(readSeconds);
}

PhHttpClient::Headers PhAxisClient::authorization(const char *method,
                                                  const std::string &uri) {
  if (!_challenge || _user.empty())
    return {};
  return {
      {"Authorization", phAxisAuthorization(*_challenge, _user, _password,
                                            method, uri, ++_count, _cnonce)}};
}

bool PhAxisClient::learn(const PhHttpClient::Response &response) {
  auto challenge = phAxisParseChallenge(headerOf(response, "WWW-Authenticate"));
  if (!challenge) {
    _problem = "The camera refused without a challenge this answers.";
    return false;
  }
  if (_problem = phAxisUnanswerable(*challenge); !_problem.empty())
    return false;
  if (_user.empty()) {
    _problem = "The camera asks for a user: set one, and its password.";
    return false;
  }
  _challenge = std::move(challenge);
  _count = 0;
  _cnonce = randomHex(8);
  return true;
}

void PhAxisClient::note(int status) {
  // Refused even answered: the user or password is wrong. Only a success says
  // the problem is gone -- a 404 from a request this camera lacks does not.
  if (status == 401 && _problem.empty())
    _problem = "The camera refused the user and password.";
  else if (status >= 200 && status < 300)
    _problem.clear();
}

PhAxisClient::Reply PhAxisClient::get(const std::string &uri) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto response = _http.get(uri, authorization("GET", uri));
    if (response.status == 401 && attempt == 0 && learn(response))
      continue;
    note(response.status);
    return {response.status, response.body};
  }
  return {};
}

PhAxisClient::Reply PhAxisClient::post(const std::string &uri,
                                       const std::string &body,
                                       const std::string &contentType) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto response =
        _http.post(uri, body, contentType, authorization("POST", uri));
    if (response.status == 401 && attempt == 0 && learn(response))
      continue;
    note(response.status);
    return {response.status, response.body};
  }
  return {};
}

int PhAxisClient::stream(
    const std::string &uri,
    const std::function<bool(const char *, size_t)> &onData) {
  if (!_challenge && !_user.empty()) {
    const Reply primed = get(kChallengePath);
    if (primed.status == 0)
      return 0;
  }
  const int status = _http.getStream(uri, onData, authorization("GET", uri));
  // A nonce gone stale: have it again before the next try.
  if (status == 401)
    _challenge.reset();
  return status;
}

std::string PhAxisClient::webSocketSession() {
  const Reply reply = get("/axis-cgi/wssession.cgi");
  if (reply.status != 200)
    return {};
  return std::string(PhString::trim(reply.body));
}

std::optional<PhAxisDeviceInfo> PhAxisClient::deviceInfo() {
  const Reply reply =
      post("/axis-cgi/basicdeviceinfo.cgi",
           R"({"apiVersion":"1.0","method":"getAllProperties"})",
           "application/json");
  if (reply.status == 200) {
    const PhArchive json = PhArchive::fromJson(reply.body);
    if (const PhArchive &p = json["data"]["propertyList"]; p.isObject()) {
      const auto text = [&](const char *key) {
        return p.value(key, std::string());
      };
      return PhAxisDeviceInfo{text("ProdFullName"), text("ProdNbr"),
                              text("Version"), text("SerialNumber")};
    }
  }
  // Refused, or not reached: the older request would be too.
  if (reply.status == 401 || reply.status == 0)
    return std::nullopt;
  // AXIS OS before basicdeviceinfo: the same, as parameters.
  const Reply params =
      get("/axis-cgi/param.cgi?action=list&group=Brand,Properties.Firmware,"
          "Properties.System.SerialNumber");
  if (params.status != 200)
    return std::nullopt;
  PhAxisDeviceInfo info;
  for (const auto line : PhString::split(params.body, '\n')) {
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos)
      continue;
    const auto key = PhString::trim(line.substr(0, eq));
    const std::string value(PhString::trim(line.substr(eq + 1)));
    if (key == "root.Brand.ProdFullName")
      info.product = value;
    else if (key == "root.Brand.ProdNbr")
      info.model = value;
    else if (key == "root.Properties.Firmware.Version")
      info.firmware = value;
    else if (key == "root.Properties.System.SerialNumber")
      info.serial = value;
  }
  return info;
}
