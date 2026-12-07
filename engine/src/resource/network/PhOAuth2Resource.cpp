#include "resource/network/PhOAuth2Resource.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhNetworkServer.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <chrono>
#include <format>
#include <mutex>
#include <optional>
#include <thread>

#include <nlohmann/json.hpp>

namespace {

using Json = nlohmann::json;

// A token this near its end is asked for again: a mail server takes a while
// to log in with it.
constexpr std::chrono::seconds kMargin{60};
// How long a sign-in waits for the browser.
constexpr std::chrono::minutes kConsentWait{5};

struct Settings {
  PhOAuth2Provider provider = PhOAuth2Provider::Custom;
  std::string tenant = "common";
  PhOAuth2Grant grant = PhOAuth2Grant::AuthorizationCode;
  std::string authorizeUrl;
  std::string tokenUrl;
  std::string clientId;
  std::string clientSecret;
  std::vector<std::string> scopes;
  std::string user;
  std::string credential;
};

std::string providerName(const Settings &s) {
  switch (s.provider) {
  case PhOAuth2Provider::Google:
    return "Google";
  case PhOAuth2Provider::Microsoft:
    return "Microsoft";
  default: {
    std::string host = phSplitUrl(s.tokenUrl).first;
    if (const size_t scheme = host.find("://"); scheme != std::string::npos)
      host.erase(0, scheme + 3);
    return host.empty() ? std::string("the provider") : host;
  }
  }
}

std::string dump(const Json &json) {
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace

struct PhOAuth2Resource::Impl {
  mutable std::mutex mutex; // all below but askMutex and the sign-in
  Settings settings;
  // Settings changed: what was asked under the old ones is not kept.
  uint64_t generation = 0;
  std::optional<PhOAuth2Token> token;
  // Refused for good, until a setting changes or a person signs in.
  std::string refusal;
  // A refresh token the provider turned into another: used while the secret
  // still says the old one (one given at launch is not written over).
  std::string rotatedFrom;
  std::string rotatedTo;
  mutable PhStatus status;

  // One ask at a time: two users at once take the same token.
  std::mutex askMutex;

  std::mutex signInMutex;
  std::shared_ptr<PhOAuth2Consent> consent;
  std::jthread signIn;

  Settings snapshot() const {
    std::lock_guard lock(mutex);
    return settings;
  }

  // The status while nothing is asked: what the person does next.
  void idle() {
    const Settings s = snapshot();
    if (s.clientId.empty())
      status.info("Give the client id of the app registered with " +
                  providerName(s) + ".");
    else if (s.grant == PhOAuth2Grant::ClientCredentials)
      status.info("Asks for a token when it is used (Test asks now).",
                  {"test"});
    else if (s.credential.empty())
      status.info("Name the secret to keep the sign-in in (credential), then "
                  "Authorize.");
    else if (!phSecret(s.credential))
      status.info("Not signed in: press Authorize.", {"authorize"});
    else
      status.info("Signed in before: asks for a token when it is used.",
                  {"test"});
  }

  // The refresh token to use, or empty.
  std::string refreshToken(const Settings &s) {
    const std::string secret = phSecret(s.credential).value_or("");
    std::lock_guard lock(mutex);
    if (!rotatedTo.empty() && secret == rotatedFrom)
      return rotatedTo;
    return secret;
  }

  // Kept as the secret, and used until the secret says it.
  void keepRefreshToken(const Settings &s, const std::string &token) {
    {
      std::lock_guard lock(mutex);
      rotatedFrom = phSecret(s.credential).value_or("");
      rotatedTo = token;
    }
    phSetSecret(s.credential, token);
  }
};

PhOAuth2Resource::PhOAuth2Resource() : _impl(std::make_shared<Impl>()) {
  _impl->status.setOwner(this);
  _impl->idle();
}

PhOAuth2Resource::~PhOAuth2Resource() { cancelAuthorization(); }

PhOAuth2Client PhOAuth2Resource::client(std::string &why) const {
  const Settings s = _impl->snapshot();
  PhOAuth2Client client;
  client.clientId = s.clientId;
  client.scopes = s.scopes;
  const bool signsIn = s.grant == PhOAuth2Grant::AuthorizationCode;
  switch (s.provider) {
  case PhOAuth2Provider::Google:
    client.authorizeUrl = "https://accounts.google.com/o/oauth2/v2/auth";
    client.tokenUrl = "https://oauth2.googleapis.com/token";
    if (client.scopes.empty() && signsIn)
      client.scopes = {"https://mail.google.com/"};
    // A refresh token every time, not only the first.
    client.authorizeFields = {{"access_type", "offline"},
                              {"prompt", "consent"}};
    break;
  case PhOAuth2Provider::Microsoft: {
    const std::string tenant = s.tenant.empty() ? "common" : s.tenant;
    client.authorizeUrl = std::format(
        "https://login.microsoftonline.com/{}/oauth2/v2.0/authorize", tenant);
    client.tokenUrl = std::format(
        "https://login.microsoftonline.com/{}/oauth2/v2.0/token", tenant);
    if (client.scopes.empty() && signsIn)
      client.scopes = {"https://outlook.office.com/IMAP.AccessAsUser.All",
                       "https://outlook.office.com/SMTP.Send",
                       "offline_access"};
    // What its app registrations take for a desktop app.
    client.redirectHost = "localhost";
    break;
  }
  default:
    client.authorizeUrl = s.authorizeUrl;
    client.tokenUrl = s.tokenUrl;
    break;
  }
  if (!s.user.empty() && signsIn)
    client.authorizeFields.emplace_back("login_hint", s.user);

  if (s.clientId.empty()) {
    why = "Give the client id of the app registered with " + providerName(s) +
          ".";
    return client;
  }
  if (s.provider == PhOAuth2Provider::Custom &&
      (client.tokenUrl.empty() || (signsIn && client.authorizeUrl.empty()))) {
    why = signsIn ? "Give the provider's authorize and token URLs."
                  : "Give the provider's token URL.";
    return client;
  }
  if (!s.clientSecret.empty()) {
    const auto secret = phSecret(s.clientSecret);
    if (!secret) {
      why = phNoSecretMessage(s.clientSecret);
      return client;
    }
    client.clientSecret = *secret;
  } else if (!signsIn) {
    why = "Name the client's secret (clientSecret): it signs in with it.";
  }
  return client;
}

PhOAuth2Result PhOAuth2Resource::accessToken() {
  const auto kept = [&]() -> std::optional<PhOAuth2Result> {
    std::lock_guard lock(_impl->mutex);
    PhOAuth2Result result;
    if (!_impl->refusal.empty()) {
      result.error = _impl->refusal;
      result.refused = true;
      return result;
    }
    if (_impl->token && !_impl->token->expiresWithin(kMargin)) {
      result.ok = true;
      result.token = *_impl->token;
      return result;
    }
    return std::nullopt;
  };
  if (auto result = kept())
    return *result;

  std::lock_guard ask(_impl->askMutex);
  // Another caller may have asked meanwhile.
  if (auto result = kept())
    return *result;

  uint64_t generation;
  Settings s;
  {
    std::lock_guard lock(_impl->mutex);
    generation = _impl->generation;
    s = _impl->settings;
  }
  PhOAuth2Result result;
  std::string why;
  const PhOAuth2Client made = client(why);
  if (!why.empty()) {
    result.error = why;
    return result;
  }
  std::string refreshToken;
  if (s.grant == PhOAuth2Grant::ClientCredentials) {
    result = phOAuth2ClientCredentials(made);
  } else {
    refreshToken = _impl->refreshToken(s);
    if (s.credential.empty() || refreshToken.empty()) {
      result.error = std::format("Not signed in to {}: press Authorize on {}.",
                                 providerName(s), getName());
      _impl->status.info(result.error, {"authorize"});
      return result;
    }
    result = phOAuth2Refresh(made, refreshToken);
  }

  {
    std::lock_guard lock(_impl->mutex);
    if (generation != _impl->generation)
      return result; // asked under settings since changed: not kept
    if (result.ok) {
      _impl->token = result.token;
    } else if (result.refused) {
      _impl->refusal =
          s.grant == PhOAuth2Grant::ClientCredentials
              ? result.error
              : result.error + " Press Authorize to sign in again.";
      result.error = _impl->refusal;
    }
  }
  // Said outside the lock: a status tells listeners, which may read back.
  if (result.ok) {
    if (!result.token.refreshToken.empty() &&
        result.token.refreshToken != refreshToken)
      _impl->keepRefreshToken(s, result.token.refreshToken);
    _impl->status.ok(
        s.user.empty()
            ? std::format("Signed in to {}.", providerName(s))
            : std::format("Signed in to {} as {}.", providerName(s), s.user));
  } else if (result.refused) {
    _impl->status.error(
        result.error,
        {s.grant == PhOAuth2Grant::ClientCredentials ? "test" : "authorize"});
    PH_LOG_ERROR("OAuth2: {}", result.error);
  } else {
    _impl->status.warning(result.error, {"test"});
  }
  return result;
}

void PhOAuth2Resource::invalidate(const std::string &token) {
  std::lock_guard lock(_impl->mutex);
  if (_impl->token && _impl->token->accessToken == token)
    _impl->token.reset();
}

std::string PhOAuth2Resource::authorize() {
  const Settings s = _impl->snapshot();
  Json out = {{"ok", false}};
  if (s.grant == PhOAuth2Grant::ClientCredentials) {
    out["error"] = "It signs in with the client's own secret: there is no "
                   "one to authorize. Test asks for a token.";
    return dump(out);
  }
  std::string why;
  const PhOAuth2Client made = client(why);
  if (why.empty() && s.credential.empty())
    why = "Name the secret to keep the sign-in in (credential) first.";
  if (!why.empty()) {
    out["error"] = why;
    return dump(out);
  }

  cancelAuthorization();
  auto consent = std::make_shared<PhOAuth2Consent>();
  const std::string url = consent->start(made, why);
  if (url.empty()) {
    out["error"] = why;
    return dump(out);
  }
  _impl->status.info(
      std::format("Waiting for the sign-in to {} in the browser.",
                  providerName(s)),
      {"cancelAuthorization"});
  {
    std::lock_guard lock(_impl->signInMutex);
    _impl->consent = consent;
    _impl->signIn = std::jthread([impl = _impl, consent, s] {
      PhOAuth2Result result = consent->wait(kConsentWait);
      if (result.ok && result.token.refreshToken.empty()) {
        result.ok = false;
        result.error = std::format("{} gave no refresh token: it keeps the "
                                   "one it gave before, which this machine "
                                   "does not have. Remove the app's access "
                                   "in the account, then Authorize again.",
                                   providerName(s));
      }
      if (!result.ok) {
        if (result.error == "The sign-in was cancelled.")
          impl->idle();
        else
          impl->status.error(result.error, {"authorize"});
        return;
      }
      impl->keepRefreshToken(s, result.token.refreshToken);
      {
        std::lock_guard lock(impl->mutex);
        impl->refusal.clear();
        impl->token = result.token;
      }
      PH_LOG_INFO("OAuth2: signed in to {}", providerName(s));
      impl->status.ok(
          s.user.empty()
              ? std::format("Signed in to {}.", providerName(s))
              : std::format("Signed in to {} as {}.", providerName(s), s.user));
    });
  }
  if (auto *network = PhEngine::getInstance().findSubsystem<PhNetworkServer>())
    network->requestOpenUrl(
        url, std::format("Sign in to {} for '{}'", providerName(s), getName()));
  out["ok"] = true;
  out["url"] = url;
  return dump(out);
}

void PhOAuth2Resource::cancelAuthorization() {
  std::jthread ending;
  {
    std::lock_guard lock(_impl->signInMutex);
    if (_impl->consent)
      _impl->consent->cancel();
    _impl->consent.reset();
    ending = std::move(_impl->signIn);
  }
  // Joined here, outside the lock: it may be exchanging the code.
}

std::string PhOAuth2Resource::test() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->refusal.clear();
    _impl->token.reset();
  }
  const PhOAuth2Result result = accessToken();
  Json out = {{"ok", result.ok}};
  if (!result.ok) {
    out["error"] = result.error;
  } else {
    if (result.token.expiresAt != std::chrono::system_clock::time_point{})
      out["expiresIn"] =
          std::chrono::duration_cast<std::chrono::seconds>(
              result.token.expiresAt - std::chrono::system_clock::now())
              .count();
    out["scope"] = result.token.scope;
  }
  return dump(out);
}

PhDiagnostic PhOAuth2Resource::getStatus() const { return _impl->status.get(); }

void PhOAuth2Resource::settingChanged(std::string_view name) {
  {
    std::lock_guard lock(_impl->mutex);
    ++_impl->generation;
    _impl->token.reset();
    _impl->refusal.clear();
  }
  _impl->idle();
  notifyPropertyChanged(name);
}

// A setting the tokens are asked with: changing it lets go of the token and
// a refusal.
#define PH_OAUTH2_SETTING(Type, Arg, Get, Set, field, name)                    \
  Type PhOAuth2Resource::Get() const {                                         \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhOAuth2Resource::Set(Arg value) {                                      \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    settingChanged(name);                                                      \
  }

#define PH_OAUTH2_TEXT(Get, Set, field, name)                                  \
  PH_OAUTH2_SETTING(std::string, const std::string &, Get, Set, field, name)

PH_OAUTH2_SETTING(PhOAuth2Provider, PhOAuth2Provider, getProvider, setProvider,
                  provider, "provider")
PH_OAUTH2_TEXT(getTenant, setTenant, tenant, "tenant")
PH_OAUTH2_SETTING(PhOAuth2Grant, PhOAuth2Grant, getGrant, setGrant, grant,
                  "grant")
PH_OAUTH2_TEXT(getAuthorizeUrl, setAuthorizeUrl, authorizeUrl, "authorizeUrl")
PH_OAUTH2_TEXT(getTokenUrl, setTokenUrl, tokenUrl, "tokenUrl")
PH_OAUTH2_TEXT(getClientId, setClientId, clientId, "clientId")
PH_OAUTH2_TEXT(getClientSecret, setClientSecret, clientSecret, "clientSecret")
PH_OAUTH2_SETTING(std::vector<std::string>, const std::vector<std::string> &,
                  getScopes, setScopes, scopes, "scopes")
PH_OAUTH2_TEXT(getUser, setUser, user, "user")
PH_OAUTH2_TEXT(getCredential, setCredential, credential, "credential")

PH_REGISTRATION {
  constexpr int kCustom = static_cast<int>(PhOAuth2Provider::Custom);
  constexpr int kMicrosoft = static_cast<int>(PhOAuth2Provider::Microsoft);

  PhEnum<PhOAuth2Provider>("OAuth2Provider")
      .module("Resource")
      .value("Custom", PhOAuth2Provider::Custom)
      .value("Google", PhOAuth2Provider::Google)
      .value("Microsoft", PhOAuth2Provider::Microsoft);

  PhEnum<PhOAuth2Grant>("OAuth2Grant")
      .module("Resource")
      .value("AuthorizationCode", PhOAuth2Grant::AuthorizationCode)
      .value("ClientCredentials", PhOAuth2Grant::ClientCredentials);

  PhType<PhOAuth2Resource>("OAuth2Resource")
      .module("Resource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::AssetIcon, "key")
      .type_meta("label", std::string("OAuth2"))
      .type_meta(PhMeta::Description,
                 "An account at an OAuth2 provider (Google, Microsoft, any "
                 "other): a Mail Sender, a Mailbox, a Webhook Sender or an "
                 "HTTP Request names it and gets its access tokens from here. "
                 "A person signs in once in the browser (Authorize).")
      .property("provider", &PhOAuth2Resource::getProvider,
                &PhOAuth2Resource::setProvider)
      .meta(PhMeta::Description,
            "Google and Microsoft fill in the URLs, and the mail scopes when "
            "scopes is empty. Custom takes the URLs below.")
      .property("tenant", &PhOAuth2Resource::getTenant,
                &PhOAuth2Resource::setTenant)
      .meta(PhMeta::EditorVisibleWhen, "provider")
      .meta(PhMeta::EditorVisibleEquals, kMicrosoft)
      .meta(PhMeta::Description,
            "The Microsoft directory: common (any account), organizations, "
            "consumers, or the tenant's id or domain.")
      .property("grant", &PhOAuth2Resource::getGrant,
                &PhOAuth2Resource::setGrant)
      .meta(PhMeta::Description,
            "AuthorizationCode: a person signs in once (Authorize). "
            "ClientCredentials: the app signs in with its own secret, with no "
            "person (a service's API).")
      .property("authorizeUrl", &PhOAuth2Resource::getAuthorizeUrl,
                &PhOAuth2Resource::setAuthorizeUrl)
      .meta(PhMeta::EditorVisibleWhen, "provider")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description, "Where the browser signs in: "
                                 "https://auth.example.com/oauth2/authorize.")
      .property("tokenUrl", &PhOAuth2Resource::getTokenUrl,
                &PhOAuth2Resource::setTokenUrl)
      .meta(PhMeta::EditorVisibleWhen, "provider")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "Where tokens are asked for: https://auth.example.com/oauth2/token "
            "(https only).")
      .property("clientId", &PhOAuth2Resource::getClientId,
                &PhOAuth2Resource::setClientId)
      .meta(PhMeta::Description,
            "The id of the app registered with the provider (Google Cloud "
            "console: a Desktop app; Microsoft Entra: a public client with "
            "the redirect http://localhost).")
      .property("clientSecret", &PhOAuth2Resource::getClientSecret,
                &PhOAuth2Resource::setClientSecret)
      .meta(PhMeta::Description,
            "The name of the secret that is the app's client secret, when it "
            "has one (Google's Desktop apps do; ClientCredentials needs one).")
      .property("scopes", &PhOAuth2Resource::getScopes,
                &PhOAuth2Resource::setScopes)
      .meta(PhMeta::Description,
            "What it asks to be let do. Empty: the provider's mail scopes "
            "(read and send mail).")
      .property("user", &PhOAuth2Resource::getUser, &PhOAuth2Resource::setUser)
      .meta(PhMeta::Description,
            "The account (lobby@example.com): suggested when signing in, and "
            "the user a mail asset logs in as when it gives none.")
      .property("credential", &PhOAuth2Resource::getCredential,
                &PhOAuth2Resource::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret the sign-in is kept in (its refresh "
            "token): Authorize writes it to this machine's settings; a "
            "runtime gets it with --secret name=....")
      .readonly_property("status", &PhOAuth2Resource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("authorize", &PhOAuth2Resource::authorize)
      .meta(PhMeta::AssetAction, "Authorize")
      .meta(PhMeta::Description,
            "Signs in: the person's browser opens the provider's page, and "
            "the sign-in it gives is kept in credential. Says the URL (JSON: "
            "ok, url, error) for a browser elsewhere to open.")
      .method("cancelAuthorization", &PhOAuth2Resource::cancelAuthorization)
      .meta(PhMeta::Description, "Stops waiting for a sign-in.")
      .method("test", &PhOAuth2Resource::test)
      .meta(PhMeta::AssetAction, "Test")
      .meta(PhMeta::Description,
            "Asks for a token now and says how it went (JSON: ok, error, "
            "expiresIn, scope). Tries again what was refused.");
}
