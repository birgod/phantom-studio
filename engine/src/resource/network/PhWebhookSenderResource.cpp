#include "resource/network/PhWebhookSenderResource.hpp"

#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhRetry.hpp"
#include "network/PhTls.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhOAuth2Resource.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>
#include <psa/crypto.h>

namespace {

using Clock = std::chrono::steady_clock;

// A wait the other end asks for (Retry-After) is kept to this.
constexpr std::chrono::minutes kLongestWait{5};
// Our own waits double up to this.
constexpr std::chrono::minutes kLongestDelay{1};

struct Settings {
  std::string url;
  std::string urlSecret;
  PhWebhookAuth auth; // its secret is filled in when it opens
  std::string credential;
  // An Authorization: Bearer from its tokens on every call.
  std::shared_ptr<PhOAuth2Resource> oauth;
  PhWebhookFormat format = PhWebhookFormat::Json;
  std::string contentType = "application/json";
  std::map<std::string, std::string> headers;
  double timeout = 10.0;
  int retries = 5;
  double retryDelay = 1.0;
  int queueLimit = 1000;
};

// "https://hooks.slack.com/services/..." -> "hooks.slack.com": all a status
// says, as the rest may be the secret.
std::string hostOf(const std::string &url) {
  std::string base = phSplitUrl(url).first;
  if (const size_t scheme = base.find("://"); scheme != std::string::npos)
    base.erase(0, scheme + 3);
  if (const size_t at = base.rfind('@'); at != std::string::npos)
    base.erase(0, at + 1);
  return base;
}

std::string messageId() {
  uint8_t bytes[12] = {};
  if (phTlsInitialize())
    psa_generate_random(bytes, sizeof(bytes));
  return "msg_" + phHexEncode(std::string_view(
                      reinterpret_cast<const char *>(bytes), sizeof(bytes)));
}

int64_t unixSeconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

bool retryable(int status) {
  return status == 0 || status == 408 || status == 429 || status >= 500;
}

PhWebhookOutcome failure(std::string why) {
  PhWebhookOutcome outcome;
  outcome.error = std::move(why);
  return outcome;
}

std::string toJson(const PhWebhookOutcome &outcome) {
  nlohmann::json out = {{"ok", outcome.ok},
                        {"status", outcome.status},
                        {"response", outcome.response},
                        {"attempts", outcome.attempts}};
  if (!outcome.error.empty())
    out["error"] = outcome.error;
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

struct Message {
  std::string body;
  // Stable across its tries: a receiver knows a resend by it.
  std::string id = messageId();
  std::promise<PhWebhookOutcome> promise;
  int attempts = 0;
  // The one being tried: not dropped from under the driver.
  bool sending = false;
};

} // namespace

struct PhWebhookSenderResource::Impl {
  mutable std::mutex settingsMutex;
  Settings settings;

  std::mutex queueMutex; // all below
  std::condition_variable queueChanged;
  std::deque<std::shared_ptr<Message>> queue;
  bool accepting = false; // in use: what is sent now waits for its turn
  // Why it cannot send, until it opens or the settings change: what is sent
  // meanwhile fails with it at once, rather than waiting for nothing.
  std::string refused;
  int dropped = 0;

  Settings snapshot() const {
    std::lock_guard lock(settingsMutex);
    return settings;
  }

  std::future<PhWebhookOutcome> push(std::string body) {
    auto message = std::make_shared<Message>();
    message->body = std::move(body);
    auto future = message->promise.get_future();
    const auto limit = static_cast<size_t>(std::max(snapshot().queueLimit, 1));
    std::vector<std::shared_ptr<Message>> overflowed;
    {
      std::lock_guard lock(queueMutex);
      if (!accepting) {
        message->promise.set_value(
            failure("The webhook is not in use: nothing that uses it is "
                    "running."));
        return future;
      }
      if (!refused.empty()) {
        message->promise.set_value(failure(refused));
        return future;
      }
      queue.push_back(message);
      for (auto it = queue.begin();
           queue.size() > limit && it != queue.end();) {
        if ((*it)->sending) {
          ++it;
          continue;
        }
        overflowed.push_back(std::move(*it));
        it = queue.erase(it);
        ++dropped;
      }
    }
    for (const auto &late : overflowed)
      late->promise.set_value(failure(std::format(
          "Dropped: more than {} waited to be sent (queueLimit).", limit)));
    queueChanged.notify_one();
    return future;
  }

  // What waits fails with `why`; `refuse` keeps failing what comes until
  // it opens.
  void answerWaiting(const std::string &why, bool refuse) {
    std::deque<std::shared_ptr<Message>> left;
    {
      std::lock_guard lock(queueMutex);
      if (refuse)
        refused = why;
      left.swap(queue);
    }
    for (const auto &message : left)
      message->promise.set_value(failure(why));
  }

  void clearRefusal() {
    std::lock_guard lock(queueMutex);
    refused.clear();
  }
};

namespace {

// Sends what waits, in turn, on the asset's thread. The one at the front is
// tried until it is taken or given up on; those behind it wait, so they
// arrive in the order they were sent.
class SenderDriver final : public PhDeviceResource::Driver {
public:
  SenderDriver(PhWebhookSenderResource::Impl &impl, PhStatus &status,
               Settings settings, std::string url)
      : _impl(impl), _status(status), _settings(std::move(settings)),
        _host(hostOf(url)), _client(phSplitUrl(url).first),
        _path(phSplitUrl(url).second) {
    const int seconds =
        std::max(1, static_cast<int>(std::ceil(_settings.timeout)));
    _client.setConnectionTimeout(seconds);
    _client.setReadTimeout(seconds);
    _client.setDefaultHeader("User-Agent", "PhantomStudio");
    for (const auto &[name, value] : _settings.headers)
      _client.setDefaultHeader(name, value);
  }

  ~SenderDriver() override {
    // The next driver tries it again, and until then it may be dropped.
    std::lock_guard lock(_impl.queueMutex);
    if (!_impl.queue.empty())
      _impl.queue.front()->sending = false;
  }

  std::string describe() const override { return "Sends to " + _host; }

  bool pump(std::chrono::milliseconds budget) override {
    std::shared_ptr<Message> message;
    {
      std::unique_lock lock(_impl.queueMutex);
      const auto until = std::min(Clock::now() + budget, _nextAttempt);
      _impl.queueChanged.wait_until(lock, until, [&] {
        return !_impl.accepting ||
               (!_impl.queue.empty() && Clock::now() >= _nextAttempt);
      });
      if (!_impl.accepting || _impl.queue.empty() ||
          Clock::now() < _nextAttempt)
        return true;
      message = _impl.queue.front();
      message->sending = true;
    }
    attempt(*message);
    return true;
  }

private:
  // The token the call carries: false, with the call answered or put off,
  // when the OAuth2 asset has none to give.
  bool bearer(Message &message, std::string &token) {
    const PhOAuth2Result result = _settings.oauth->accessToken();
    if (result.ok) {
      token = result.token.accessToken;
      return true;
    }
    if (result.temporary &&
        message.attempts <= std::max(_settings.retries, 0)) {
      _nextAttempt = Clock::now() +
                     phBackoff(std::chrono::milliseconds(static_cast<int64_t>(
                                   _settings.retryDelay * 1000.0)),
                               message.attempts, kLongestDelay);
      std::lock_guard lock(_impl.queueMutex);
      message.sending = false;
      _status.warning(result.error, {"test"});
      return false;
    }
    PhWebhookOutcome outcome;
    outcome.error = result.error;
    outcome.attempts = message.attempts;
    _status.error(result.error);
    PH_LOG_WARN("Webhook: {}", result.error);
    finish(std::move(outcome));
    return false;
  }

  PhHttpClient::Response post(Message &message, const std::string &token) {
    PhHttpClient::Headers headers;
    for (auto &header : phWebhookSignatureHeaders(_settings.auth, message.body,
                                                  message.id, unixSeconds()))
      headers.push_back(std::move(header));
    if (!token.empty())
      headers.emplace_back("Authorization", "Bearer " + token);
    return _client.post(_path, message.body, _settings.contentType, headers);
  }

  void attempt(Message &message) {
    ++message.attempts;
    std::string token;
    if (_settings.oauth && !bearer(message, token))
      return;
    PhHttpClient::Response response = post(message, token);
    if (response.status == 401 && _settings.oauth) {
      // It may have ended early or been revoked: once more with a new one.
      _settings.oauth->invalidate(token);
      const PhOAuth2Result again = _settings.oauth->accessToken();
      if (again.ok && again.token.accessToken != token)
        response = post(message, again.token.accessToken);
    }

    if (response.ok()) {
      PhWebhookOutcome outcome;
      outcome.ok = true;
      outcome.status = response.status;
      outcome.response = response.body;
      outcome.attempts = message.attempts;
      finish(std::move(outcome));
      _status.ok(describe(), {"test"});
      return;
    }

    const std::string answer =
        response.status == 0
            ? std::format("does not answer ({})", response.error)
            : std::format("answers {}", response.status);
    if (retryable(response.status) &&
        message.attempts <= std::max(_settings.retries, 0)) {
      _nextAttempt = Clock::now() + waitBefore(message.attempts, response);
      std::lock_guard lock(_impl.queueMutex);
      message.sending = false;
      _status.warning(
          std::format("{} waiting; {} {}", _impl.queue.size(), _host, answer),
          {"test"});
      return;
    }

    PhWebhookOutcome outcome;
    outcome.status = response.status;
    outcome.response = response.body;
    outcome.attempts = message.attempts;
    if ((response.status == 401 || response.status == 403) && _settings.oauth) {
      outcome.error = std::format("{} {}: check what '{}' signs in as and "
                                  "its scopes.",
                                  _host, answer, _settings.oauth->name());
      _status.error(outcome.error, {"test"});
    } else if (response.status == 401 || response.status == 403) {
      outcome.error = std::format("{} {}: check the secret '{}'.", _host,
                                  answer, _settings.credential);
      _status.error(outcome.error, {"test"});
    } else if (retryable(response.status)) {
      outcome.error = std::format("{} {}; given up after {} tries.", _host,
                                  answer, message.attempts);
      _status.warning(outcome.error, {"test"});
    } else {
      // Sent again it would be refused the same.
      outcome.error =
          std::format("{} {} to it, which is not sent again.", _host, answer);
      _status.warning(outcome.error, {"test"});
    }
    PH_LOG_WARN("Webhook: {}", outcome.error);
    finish(std::move(outcome));
  }

  // What the other end asks for, else 1, 2, 4... times retryDelay.
  std::chrono::milliseconds
  waitBefore(int attempts, const PhHttpClient::Response &response) const {
    if (const auto asked = phRetryAfter(response.header("Retry-After")))
      return std::min<std::chrono::milliseconds>(*asked, kLongestWait);
    return phBackoff(std::chrono::milliseconds(
                         static_cast<int64_t>(_settings.retryDelay * 1000.0)),
                     attempts, kLongestDelay);
  }

  void finish(PhWebhookOutcome outcome) {
    std::shared_ptr<Message> message;
    {
      std::lock_guard lock(_impl.queueMutex);
      if (_impl.queue.empty() || !_impl.queue.front()->sending)
        return; // answered already: no longer in use
      message = std::move(_impl.queue.front());
      _impl.queue.pop_front();
    }
    _nextAttempt = {};
    message->promise.set_value(std::move(outcome));
  }

  PhWebhookSenderResource::Impl &_impl;
  PhStatus &_status;
  Settings _settings;
  std::string _host;
  PhHttpClient _client;
  std::string _path;
  Clock::time_point _nextAttempt{};
};

} // namespace

PhWebhookSenderResource::PhWebhookSenderResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->settings.auth.scheme = PhWebhookScheme::StandardWebhooks;
}

PhWebhookSenderResource::~PhWebhookSenderResource() {
  stopDriver();
  _impl->answerWaiting("The webhook asset is gone.", false);
}

std::unique_ptr<PhDeviceResource::Driver>
PhWebhookSenderResource::openDriver(std::string &why) {
  Settings s = _impl->snapshot();
  // Not able to send for a step of the person's: what is sent fails with it.
  const auto waitFor = [&](std::string step) {
    statusReporter().info(step);
    _impl->answerWaiting(std::move(step), true);
    return nullptr;
  };
  std::string url = s.url;
  if (!s.urlSecret.empty()) {
    const auto secret = phSecret(s.urlSecret);
    if (!secret) {
      why = phNoSecretMessage(s.urlSecret);
      _impl->answerWaiting(why, true);
      return nullptr;
    }
    url = *secret;
  }
  if (url.empty())
    return waitFor("Give the URL to send to (or urlSecret, the name of a "
                   "secret that is the URL).");
  if (!url.starts_with("http://") && !url.starts_with("https://")) {
    why = s.urlSecret.empty()
              ? std::format("'{}' is not an http:// or https:// URL.", url)
              : std::format("The secret '{}' is not an http:// or https:// "
                            "URL.",
                            s.urlSecret);
    _impl->answerWaiting(why, true);
    return nullptr;
  }
  if (s.auth.scheme != PhWebhookScheme::None) {
    if (s.credential.empty())
      return waitFor("Name its secret (credential): the one it signs with. "
                     "Or choose the scheme None.");
    const auto secret = phSecret(s.credential);
    if (!secret) {
      why = phNoSecretMessage(s.credential);
      _impl->answerWaiting(why, true);
      return nullptr;
    }
    s.auth.secret = *secret;
    if (phWebhookSignatureHeaders(s.auth, "", "msg_", 0).empty()) {
      why = std::format("The secret '{}' cannot sign as the scheme says{}.",
                        s.credential,
                        s.auth.scheme == PhWebhookScheme::StandardWebhooks
                            ? " (a Standard Webhooks one is whsec_ and Base64)"
                            : "");
      _impl->answerWaiting(why, true);
      return nullptr;
    }
  }
  _impl->clearRefusal();
  return std::make_unique<SenderDriver>(*_impl, statusReporter(), std::move(s),
                                        url);
}

std::chrono::milliseconds PhWebhookSenderResource::retryInterval() const {
  return std::chrono::seconds(3);
}

void PhWebhookSenderResource::onEnable() {
  {
    std::lock_guard lock(_impl->queueMutex);
    _impl->accepting = true;
    _impl->refused.clear();
    _impl->dropped = 0;
  }
  PhDeviceResource::onEnable();
}

void PhWebhookSenderResource::onDisable() {
  {
    std::lock_guard lock(_impl->queueMutex);
    _impl->accepting = false;
  }
  // The driver waiting for its turn returns, so stopping it is not a turn
  // late.
  _impl->queueChanged.notify_all();
  PhDeviceResource::onDisable();
  _impl->answerWaiting("The webhook is no longer in use: what waited to be "
                       "sent is not.",
                       false);
}

std::future<PhWebhookOutcome>
PhWebhookSenderResource::submit(std::string body) {
  return _impl->push(std::move(body));
}

std::string PhWebhookSenderResource::bodyOf(const std::string &text) const {
  const char *key = format() == PhWebhookFormat::Discord ? "content" : "text";
  return nlohmann::json{{key, text}}.dump(
      -1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::string PhWebhookSenderResource::send(const std::string &body) {
  const Settings s = _impl->snapshot();
  // Every try, and the waits between them at their longest.
  double longest = 5.0;
  for (int i = 0; i <= std::max(s.retries, 0); ++i)
    longest +=
        s.timeout +
        (i > 0 ? std::chrono::duration<double>(kLongestWait).count() : 0.0);
  const auto use = PhLease<PhWebhookSenderResource>::borrow(*this);
  auto future = submit(body);
  PhWebhookOutcome outcome;
  if (future.wait_for(std::chrono::duration<double>(longest)) ==
      std::future_status::ready)
    outcome = future.get();
  else
    outcome = failure(std::format("No outcome in {:g} s.", longest));
  return toJson(outcome);
}

std::string PhWebhookSenderResource::sendText(const std::string &text) {
  return send(bodyOf(text));
}

std::string PhWebhookSenderResource::test() {
  if (format() != PhWebhookFormat::Json)
    return sendText("A test from Phantom Studio.");
  return send(
      R"({"type":"phantom.test","text":"A test from Phantom Studio."})");
}

// A setting it sends with: changing it opens it again.
using Headers = std::map<std::string, std::string>; // no comma in a macro
#define PH_WEBHOOK_SETTING(Type, Arg, Get, Set, field, name)                   \
  Type PhWebhookSenderResource::Get() const {                                  \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhWebhookSenderResource::Set(Arg value) {                               \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    _impl->clearRefusal();                                                     \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

#define PH_WEBHOOK_TEXT(Get, Set, field, name)                                 \
  PH_WEBHOOK_SETTING(std::string, const std::string &, Get, Set, field, name)

PH_WEBHOOK_TEXT(url, setUrl, url, "url")
PH_WEBHOOK_TEXT(urlSecret, setUrlSecret, urlSecret, "urlSecret")
PH_WEBHOOK_SETTING(PhWebhookScheme, PhWebhookScheme, scheme, setScheme,
                   auth.scheme, "scheme")
PH_WEBHOOK_TEXT(credential, setCredential, credential, "credential")

PhRef<PhOAuth2Resource> PhWebhookSenderResource::oauth() const {
  std::lock_guard lock(_impl->settingsMutex);
  return _impl->settings.oauth;
}
void PhWebhookSenderResource::setOAuth(PhRef<PhOAuth2Resource> oauth) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->settings.oauth == oauth.shared())
      return;
    _impl->settings.oauth = oauth.shared();
  }
  _impl->clearRefusal();
  restartDriver();
  notifyPropertyChanged("oauth");
}
PH_WEBHOOK_TEXT(tokenHeader, setTokenHeader, auth.tokenHeader, "tokenHeader")
PH_WEBHOOK_TEXT(signatureHeader, setSignatureHeader, auth.signatureHeader,
                "signatureHeader")
PH_WEBHOOK_SETTING(PhHmacAlgorithm, PhHmacAlgorithm, algorithm, setAlgorithm,
                   auth.algorithm, "algorithm")
PH_WEBHOOK_SETTING(PhDigestEncoding, PhDigestEncoding, encoding, setEncoding,
                   auth.encoding, "encoding")
PH_WEBHOOK_TEXT(prefix, setPrefix, auth.prefix, "prefix")
PH_WEBHOOK_SETTING(PhWebhookFormat, PhWebhookFormat, format, setFormat, format,
                   "format")
PH_WEBHOOK_TEXT(contentType, setContentType, contentType, "contentType")
PH_WEBHOOK_SETTING(Headers, const Headers &, headers, setHeaders, headers,
                   "headers")
PH_WEBHOOK_SETTING(double, double, timeout, setTimeout, timeout, "timeout")
PH_WEBHOOK_SETTING(int, int, retries, setRetries, retries, "retries")
PH_WEBHOOK_SETTING(double, double, retryDelay, setRetryDelay, retryDelay,
                   "retryDelay")
PH_WEBHOOK_SETTING(int, int, queueLimit, setQueueLimit, queueLimit,
                   "queueLimit")

PH_REGISTRATION {
  // What the scheme-only rows are shown for.
  constexpr int kToken = static_cast<int>(PhWebhookScheme::Token);
  constexpr int kHmac = static_cast<int>(PhWebhookScheme::Hmac);

  PhEnum<PhWebhookFormat>("WebhookFormat")
      .module("Resource")
      .value("Json", PhWebhookFormat::Json)
      .value("Slack", PhWebhookFormat::Slack)
      .value("Discord", PhWebhookFormat::Discord);

  PhType<PhWebhookSenderResource>("WebhookSenderResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::AssetIcon, "webhook")
      .type_meta("label", std::string("Webhook Sender"))
      .type_meta(PhMeta::Description,
                 "Another service's webhook to call -- n8n, Slack, Discord, "
                 "anything that takes a POST. What is sent goes in order, "
                 "signed as its scheme says, and is sent again while the "
                 "other end is away.")
      .property("url", &PhWebhookSenderResource::url,
                &PhWebhookSenderResource::setUrl)
      .meta(PhMeta::Description,
            "Where it sends to: https://n8n.example.com/webhook/visitor. "
            "Leave it empty when urlSecret names it.")
      .property("urlSecret", &PhWebhookSenderResource::urlSecret,
                &PhWebhookSenderResource::setUrlSecret)
      .meta(PhMeta::Description,
            "The name of a secret that is the URL itself, for a service whose "
            "URL is the password (Slack, Discord, Teams): it is never saved "
            "with the project, and the status names only its host.")
      .property("scheme", &PhWebhookSenderResource::scheme,
                &PhWebhookSenderResource::setScheme)
      .meta(PhMeta::Description,
            "How it proves itself to the other end: StandardWebhooks (what a "
            "Webhook Receiver checks by default), a Token in a header, an "
            "Hmac of the body, or None (Slack and Discord, whose URL is the "
            "secret).")
      .property("credential", &PhWebhookSenderResource::credential,
                &PhWebhookSenderResource::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret it signs with, which this machine's "
            "settings (Credentials) or the launch (--secret name=...) give.")
      .property("oauth", &PhWebhookSenderResource::oauth,
                &PhWebhookSenderResource::setOAuth)
      .meta(PhMeta::Description,
            "An OAuth2 asset whose token goes with every call (Authorization: "
            "Bearer), for an API that takes those. A 401 asks it for a new "
            "one once.")
      .property("tokenHeader", &PhWebhookSenderResource::tokenHeader,
                &PhWebhookSenderResource::setTokenHeader)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kToken)
      .meta(PhMeta::Description,
            "Token: the header to put it in. Authorization carries \"Bearer "
            "<token>\", any other the token alone.")
      .property("signatureHeader", &PhWebhookSenderResource::signatureHeader,
                &PhWebhookSenderResource::setSignatureHeader)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description, "Hmac: the header to put the signature in.")
      .property("algorithm", &PhWebhookSenderResource::algorithm,
                &PhWebhookSenderResource::setAlgorithm)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description, "Hmac: the hash it signs with.")
      .property("encoding", &PhWebhookSenderResource::encoding,
                &PhWebhookSenderResource::setEncoding)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description, "Hmac: how the signature is written.")
      .property("prefix", &PhWebhookSenderResource::prefix,
                &PhWebhookSenderResource::setPrefix)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description,
            "Hmac: what comes before the signature (sha256=).")
      .property("format", &PhWebhookSenderResource::format,
                &PhWebhookSenderResource::setFormat)
      .meta(PhMeta::Description,
            "What a text becomes: {\"text\": ...} for Json and Slack, "
            "{\"content\": ...} for Discord. A body is sent as it is.")
      .property("contentType", &PhWebhookSenderResource::contentType,
                &PhWebhookSenderResource::setContentType)
      .meta(PhMeta::Description, "The Content-Type of what it sends.")
      .property("headers", &PhWebhookSenderResource::headers,
                &PhWebhookSenderResource::setHeaders)
      .meta(PhMeta::Description,
            "More headers on every call. Saved with the project: a secret "
            "goes in the credential, not here.")
      .property("timeout", &PhWebhookSenderResource::timeout,
                &PhWebhookSenderResource::setTimeout)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 300.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long one try waits for an answer before it counts as none.")
      .property("retries", &PhWebhookSenderResource::retries,
                &PhWebhookSenderResource::setRetries)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "How many times one is sent again when the other end did not "
            "take it for now (5xx, 408, 429, no answer). Any other answer is "
            "not sent again.")
      .property("retryDelay", &PhWebhookSenderResource::retryDelay,
                &PhWebhookSenderResource::setRetryDelay)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "The wait before the first resend, doubled each time up to a "
            "minute. A Retry-After from the other end stands instead.")
      .property("queueLimit", &PhWebhookSenderResource::queueLimit,
                &PhWebhookSenderResource::setQueueLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "How many wait to be sent at most, while the other end is away; "
            "past it the oldest are dropped. They wait in memory: what waits "
            "when the app stops is lost.")
      .method("send", &PhWebhookSenderResource::send)
      .params({"body"})
      .meta(PhMeta::Description,
            "Sends `body` as it is and waits for the outcome: JSON with ok, "
            "status, response and error.")
      .method("sendText", &PhWebhookSenderResource::sendText)
      .params({"text"})
      .meta(PhMeta::Description,
            "Sends `text` in the shape `format` says and waits for the "
            "outcome: JSON with ok, status, response and error.")
      .method("test", &PhWebhookSenderResource::test)
      .meta(PhMeta::Description,
            "Sends a test ({\"type\": \"phantom.test\"}, or a text to Slack "
            "and Discord) and says how it went.");
}
