#include "resource/network/PhMailSenderResource.hpp"

#include "core/PhBase64.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhRetry.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhOAuth2Resource.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <utility>

#include <nlohmann/json.hpp>

namespace {

using Clock = std::chrono::steady_clock;

// Our own waits double up to this.
constexpr std::chrono::minutes kLongestDelay{5};
// A connection left with nothing to send is closed: servers close theirs
// after a few minutes anyway.
constexpr std::chrono::seconds kIdleClose{60};
// What most services take at most (Gmail: 25 MB with its encoding).
constexpr size_t kLargestMessage = 25u * 1024u * 1024u;
// A send() from a script or the MCP waits for its outcome at most this.
constexpr double kLongestCallWait = 600.0;

struct Server {
  const char *host;
  int port;
  PhMailSecurity security;
  // Services whose SMTP user is fixed, the secret being the API key.
  const char *user;
  // Services that take an app password rather than the account's.
  bool appPassword;
};

const Server *serverOf(PhMailPreset preset) {
  using enum PhMailSecurity;
  static const Server kGmail{"smtp.gmail.com", 587, StartTls, "", true};
  static const Server kOutlook{"smtp.office365.com", 587, StartTls, "", false};
  static const Server kICloud{"smtp.mail.me.com", 587, StartTls, "", true};
  static const Server kYahoo{"smtp.mail.yahoo.com", 465, Tls, "", true};
  static const Server kSendGrid{"smtp.sendgrid.net", 587, StartTls, "apikey",
                                false};
  static const Server kResend{"smtp.resend.com", 465, Tls, "resend", false};
  static const Server kMailgun{"smtp.mailgun.org", 587, StartTls, "", false};
  static const Server kPostmark{"smtp.postmarkapp.com", 587, StartTls, "",
                                false};
  switch (preset) {
  case PhMailPreset::Gmail:
    return &kGmail;
  case PhMailPreset::Outlook:
    return &kOutlook;
  case PhMailPreset::ICloud:
    return &kICloud;
  case PhMailPreset::Yahoo:
    return &kYahoo;
  case PhMailPreset::SendGrid:
    return &kSendGrid;
  case PhMailPreset::Resend:
    return &kResend;
  case PhMailPreset::Mailgun:
    return &kMailgun;
  case PhMailPreset::Postmark:
    return &kPostmark;
  case PhMailPreset::Custom:
    break;
  }
  return nullptr;
}

struct Settings {
  PhMailPreset preset = PhMailPreset::Custom;
  std::string host;
  int port = 587;
  PhMailSecurity security = PhMailSecurity::StartTls;
  bool verifyCertificate = true;
  std::string user;
  std::string credential;
  // Logs in with its tokens (XOAUTH2) rather than the credential.
  std::shared_ptr<PhOAuth2Resource> oauth;
  std::string from;
  std::string replyTo;
  std::vector<std::string> allowedRecipients;
  int maxPerMinute = 10;
  int maxPerHour = 100;
  double timeout = 30.0;
  int retries = 5;
  double retryDelay = 10.0;
  int queueLimit = 100;

  // What the preset says, else what is given.
  std::string serverHost() const {
    const Server *server = serverOf(preset);
    return server ? server->host : host;
  }
  int serverPort() const {
    const Server *server = serverOf(preset);
    return server ? server->port : port;
  }
  PhMailSecurity serverSecurity() const {
    const Server *server = serverOf(preset);
    return server ? server->security : security;
  }
  bool checksCertificate() const {
    return serverOf(preset) != nullptr || verifyCertificate;
  }
  std::string loginUser() const {
    const Server *server = serverOf(preset);
    if (server && *server->user)
      return server->user;
    return user.empty() && oauth ? oauth->getUser() : user;
  }
  // The address it sends as: `from`, else the user when that is one.
  PhMailAddress sender() const {
    const auto addresses = phParseMailAddresses(from);
    if (!addresses.empty())
      return addresses.front();
    const std::string login = loginUser();
    return phIsMailAddress(login) ? PhMailAddress{"", login} : PhMailAddress{};
  }
};

PhMailOutcome failure(std::string why) {
  PhMailOutcome outcome;
  outcome.error = std::move(why);
  return outcome;
}

std::string toJson(const PhMailOutcome &outcome) {
  nlohmann::json out = {{"ok", outcome.ok},
                        {"code", outcome.code},
                        {"reply", outcome.reply},
                        {"attempts", outcome.attempts},
                        {"messageId", outcome.messageId}};
  if (!outcome.error.empty())
    out["error"] = outcome.error;
  if (!outcome.refused.empty())
    out["refused"] = outcome.refused;
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool allowed(const std::vector<std::string> &patterns,
             const std::string &address) {
  return patterns.empty() || phMailAddressMatches(patterns, address);
}

struct Message {
  std::string raw;
  std::string from;
  std::vector<std::string> recipients;
  std::string messageId;
  std::promise<PhMailOutcome> promise;
  int attempts = 0;
  // The one being tried: not dropped from under the driver.
  bool sending = false;
};

} // namespace

struct PhMailSenderResource::Impl {
  mutable std::mutex settingsMutex;
  Settings settings;

  std::mutex queueMutex; // all below
  std::condition_variable queueChanged;
  std::deque<std::shared_ptr<Message>> queue;
  bool accepting = false;
  // Why it cannot send until it opens or the settings change: what is sent
  // meanwhile fails with it at once.
  std::string refused;
  // When the last messages went, for the limits: the last hour's.
  std::deque<Clock::time_point> sent;
  // The connection in use, stopped by onDisable.
  PhSmtpClient *active = nullptr;

  Settings snapshot() const {
    std::lock_guard lock(settingsMutex);
    return settings;
  }

  // `held`: the asset's refusal until a setting changes (refuseUntilChanged).
  std::future<PhMailOutcome> push(PhMailMessage message,
                                  const std::string &held) {
    std::promise<PhMailOutcome> refusedAtOnce;
    auto answer = [&](std::string why) {
      refusedAtOnce.set_value(failure(std::move(why)));
      return refusedAtOnce.get_future();
    };
    const Settings s = snapshot();
    if (message.from.address.empty())
      message.from = s.sender();
    if (message.from.address.empty())
      return answer("No from: give the address it sends as (from).");
    if (message.replyTo.empty() && !s.replyTo.empty())
      message.replyTo = phParseMailAddresses(s.replyTo);

    std::vector<std::string> recipients;
    for (const auto *list : {&message.to, &message.cc, &message.bcc})
      for (const auto &address : *list)
        if (std::ranges::find(recipients, address.address) == recipients.end())
          recipients.push_back(address.address);
    if (recipients.empty())
      return answer("No recipient: give to.");
    for (const auto &recipient : recipients) {
      if (!phIsMailAddress(recipient))
        return answer(std::format("'{}' is not a mail address.", recipient));
      if (!allowed(s.allowedRecipients, recipient))
        return answer(std::format("{} is not in allowedRecipients: not sent.",
                                  recipient));
    }

    auto queued = std::make_shared<Message>();
    if (message.messageId.empty())
      message.messageId = phMakeMessageId(message.from.address);
    // Written once, so every try sends the same message (its Date and
    // Message-ID): a receiver can tell a resend.
    queued->raw = phWriteMime(message);
    if (queued->raw.size() > kLargestMessage)
      return answer(std::format(
          "Too large to send: {:.1f} MB with its encoding, {} MB at most.",
          queued->raw.size() / 1048576.0, kLargestMessage / 1048576));
    queued->from = message.from.address;
    queued->recipients = std::move(recipients);
    queued->messageId = message.messageId;
    auto future = queued->promise.get_future();

    const auto limit = static_cast<size_t>(std::max(s.queueLimit, 1));
    std::vector<std::shared_ptr<Message>> overflowed;
    {
      std::lock_guard lock(queueMutex);
      if (!accepting)
        return answer("The mail sender is not in use: nothing that uses it is "
                      "running.");
      if (!held.empty())
        return answer(held);
      if (!refused.empty())
        return answer(refused);
      queue.push_back(queued);
      for (auto it = queue.begin();
           queue.size() > limit && it != queue.end();) {
        if ((*it)->sending) {
          ++it;
          continue;
        }
        overflowed.push_back(std::move(*it));
        it = queue.erase(it);
      }
    }
    for (const auto &late : overflowed)
      late->promise.set_value(failure(std::format(
          "Dropped: more than {} waited to be sent (queueLimit).", limit)));
    queueChanged.notify_one();
    return future;
  }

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

// Sends what waits, in turn, on the asset's thread, over one connection kept
// while there is more. The one at the front is tried until it is taken or
// given up on; those behind it wait, so they go in the order they were sent.
class SenderDriver final : public PhDeviceResource::Driver {
public:
  SenderDriver(PhMailSenderResource::Impl &impl, PhStatus &status,
               Settings settings, PhSmtpClient::Settings smtp,
               std::function<void(const std::string &)> refuse)
      : _impl(impl), _status(status), _settings(std::move(settings)),
        _smtp(std::move(smtp)), _sender(_settings.sender().address),
        _refuse(std::move(refuse)) {
    std::lock_guard lock(_impl.queueMutex);
    _impl.active = &_client;
  }

  ~SenderDriver() override {
    {
      std::lock_guard lock(_impl.queueMutex);
      _impl.active = nullptr;
      // The next driver tries it again, and until then it may be dropped.
      if (!_impl.queue.empty())
        _impl.queue.front()->sending = false;
    }
    _client.close();
  }

  std::string describe() const override {
    return std::format("Sends as {} via {}", _sender, _smtp.host);
  }

  // How it is when nothing is wrong.
  void reportFine() {
    if (_smtp.tls.verify)
      _status.ok(describe(), {"test"});
    else
      _status.warning(describe() + ": its certificate is not checked",
                      {"test"});
  }

  bool pump(std::chrono::milliseconds budget) override {
    // Here, not on opening: what opened it says "running" after that.
    if (!std::exchange(_reported, true))
      reportFine();
    std::shared_ptr<Message> message;
    bool idle = false;
    {
      std::unique_lock lock(_impl.queueMutex);
      const auto now = Clock::now();
      auto until = now + budget;
      if (_nextAttempt > now)
        until = std::min(until, _nextAttempt);
      const auto allowedAt = rateAllowedAt(now);
      if (allowedAt > now)
        until = std::min(until, allowedAt);
      _impl.queueChanged.wait_until(lock, until, [&] {
        const auto t = Clock::now();
        return !_impl.accepting || (!_impl.queue.empty() && t >= _nextAttempt &&
                                    t >= rateAllowedAt(t));
      });
      const auto t = Clock::now();
      if (!_impl.accepting || _impl.queue.empty()) {
        idle = true;
      } else if (t >= _nextAttempt) {
        if (t < rateAllowedAt(t)) {
          _status.warning(std::format("{} waiting: {} a minute and {} an "
                                      "hour at most",
                                      _impl.queue.size(),
                                      _settings.maxPerMinute,
                                      _settings.maxPerHour),
                          {"test"});
          return true;
        }
        message = _impl.queue.front();
        message->sending = true;
      }
    }
    if (idle) {
      if (_client.isOpen() && Clock::now() - _lastUsed > kIdleClose)
        _client.close();
      return true;
    }
    if (message)
      attempt(*message);
    // Refused for good: closed until a setting changes or Test.
    return !_refused && !_closed;
  }

private:
  // When the next may go, as the limits say. Under queueMutex.
  Clock::time_point rateAllowedAt(Clock::time_point now) {
    auto &sent = _impl.sent;
    while (!sent.empty() && now - sent.front() >= std::chrono::hours(1))
      sent.pop_front();
    Clock::time_point at{};
    const auto perHour = static_cast<size_t>(std::max(_settings.maxPerHour, 1));
    if (sent.size() >= perHour)
      at = sent[sent.size() - perHour] + std::chrono::hours(1);
    const auto perMinute =
        static_cast<size_t>(std::max(_settings.maxPerMinute, 1));
    if (sent.size() >= perMinute)
      at =
          std::max(at, sent[sent.size() - perMinute] + std::chrono::minutes(1));
    return at;
  }

  // A new connection, with the secret as it is now: one fixed since a
  // refusal is used without opening the asset again.
  PhSmtpClient::Result connect() {
    if (_settings.oauth) {
      const PhOAuth2Result token = _settings.oauth->accessToken();
      if (!token.ok) {
        PhSmtpClient::Result failed;
        failed.error = token.error;
        failed.temporary = token.temporary;
        _signedOut = !token.temporary;
        return failed;
      }
      _smtp.accessToken = token.token.accessToken;
      PhSmtpClient::Result opened = _client.open(_smtp);
      if (!opened.ok && opened.authFailed) {
        // It may have ended early or been revoked: once more with a new one.
        _settings.oauth->invalidate(token.token.accessToken);
        const PhOAuth2Result again = _settings.oauth->accessToken();
        if (again.ok && again.token.accessToken != token.token.accessToken) {
          _smtp.accessToken = again.token.accessToken;
          opened = _client.open(_smtp);
        }
      }
      return opened;
    }
    if (!_settings.credential.empty() && !_smtp.user.empty()) {
      const auto secret = phSecret(_settings.credential);
      if (!secret) {
        PhSmtpClient::Result missing;
        missing.error = phNoSecretMessage(_settings.credential);
        return missing;
      }
      _smtp.password = *secret;
    }
    return _client.open(_smtp);
  }

  void attempt(Message &message) {
    ++message.attempts;
    bool reused = _client.isOpen();
    if (!reused) {
      const PhSmtpClient::Result opened = connect();
      if (!opened.ok) {
        failed(message, opened, true);
        return;
      }
    }
    PhSmtpClient::Result result =
        _client.send(message.from, message.recipients, message.raw);
    // A connection kept while idle may have been closed by the server: once
    // more on a new one, as the same try.
    if (!result.ok && reused && result.code == 0) {
      const PhSmtpClient::Result opened = connect();
      if (!opened.ok) {
        failed(message, opened, true);
        return;
      }
      result = _client.send(message.from, message.recipients, message.raw);
    }
    _lastUsed = Clock::now();
    if (!result.ok) {
      failed(message, result, false);
      return;
    }
    {
      std::lock_guard lock(_impl.queueMutex);
      _impl.sent.push_back(Clock::now());
    }
    PhMailOutcome outcome;
    outcome.ok = true;
    outcome.code = result.code;
    outcome.reply = result.reply;
    outcome.refused = result.refused;
    outcome.error = result.error;
    outcome.attempts = message.attempts;
    outcome.messageId = message.messageId;
    if (!result.refused.empty()) {
      _status.warning(result.error, {"test"});
      PH_LOG_WARN("Mail: {}", result.error);
    } else {
      reportFine();
    }
    finish(std::move(outcome));
  }

  void failed(Message &message, const PhSmtpClient::Result &result,
              bool opening) {
    if (std::exchange(_signedOut, false)) {
      // Waits for the OAuth2 asset's sign-in, which no setting here changes:
      // closed, and opened again once it is signed in.
      _status.error(result.error);
      _impl.answerWaiting(result.error, false);
      _closed = true;
      return;
    }
    if (result.authFailed || (opening && !result.temporary)) {
      // Not something a later try fixes: everything waiting fails with it,
      // and so does what comes, until a setting changes or test().
      std::string why = result.error;
      if (result.authFailed && _settings.oauth) {
        why = std::format("{} refused the OAuth2 login ({}): {} -- check "
                          "that '{}' signs in as {} and asks for the mail "
                          "scopes.",
                          _smtp.host, result.code, result.reply,
                          _settings.oauth->getName(), _smtp.user);
      } else if (result.authFailed) {
        const Server *server = serverOf(_settings.preset);
        why = std::format("{} refused the login ({}): {} -- check the secret "
                          "'{}'{}.",
                          _smtp.host, result.code, result.reply,
                          _settings.credential,
                          server && server->appPassword
                              ? " (this service wants an app password, not "
                                "the account's)"
                              : "");
      }
      _refuse(why);
      _refused = true;
      _impl.answerWaiting(why, false);
      return;
    }
    if (result.temporary &&
        message.attempts <= std::max(_settings.retries, 0)) {
      _nextAttempt = Clock::now() +
                     phBackoff(std::chrono::milliseconds(static_cast<int64_t>(
                                   _settings.retryDelay * 1000.0)),
                               message.attempts, kLongestDelay);
      std::lock_guard lock(_impl.queueMutex);
      message.sending = false;
      _status.warning(
          std::format("{} waiting; {}", _impl.queue.size(), result.error),
          {"test"});
      return;
    }
    PhMailOutcome outcome;
    outcome.code = result.code;
    outcome.reply = result.reply;
    outcome.refused = result.refused;
    outcome.attempts = message.attempts;
    outcome.messageId = message.messageId;
    outcome.error = result.temporary
                        ? std::format("{}; given up after {} tries.",
                                      result.error, message.attempts)
                        : result.error;
    // One message refused (an unknown recipient) says nothing of the rest.
    _status.warning(outcome.error, {"test"});
    PH_LOG_WARN("Mail: {}", outcome.error);
    finish(std::move(outcome));
  }

  void finish(PhMailOutcome outcome) {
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

  PhMailSenderResource::Impl &_impl;
  PhStatus &_status;
  Settings _settings;
  PhSmtpClient::Settings _smtp;
  std::string _sender;
  PhSmtpClient _client;
  Clock::time_point _nextAttempt{};
  Clock::time_point _lastUsed{};
  bool _reported = false;
  std::function<void(const std::string &)> _refuse;
  bool _refused = false;
  // The OAuth2 asset has no token to give until a person signs in.
  bool _signedOut = false;
  bool _closed = false;
};

} // namespace

PhMailSenderResource::PhMailSenderResource()
    : _impl(std::make_shared<Impl>()) {}

PhMailSenderResource::~PhMailSenderResource() {
  stopDriver();
  _impl->answerWaiting("The mail sender asset is gone.", false);
}

std::unique_ptr<PhDeviceResource::Driver>
PhMailSenderResource::openDriver(std::string &why) {
  const Settings s = _impl->snapshot();
  // Not able to send for a step of the person's: what is sent fails with it.
  const auto waitFor = [&](std::string step) {
    status().info(step);
    _impl->answerWaiting(std::move(step), true);
    return nullptr;
  };
  const auto refuse = [&](std::string reason) {
    why = std::move(reason);
    _impl->answerWaiting(why, true);
    return nullptr;
  };

  PhSmtpClient::Settings smtp;
  smtp.host = s.serverHost();
  if (smtp.host.empty())
    return waitFor("Give the SMTP server's host, or choose a preset.");
  smtp.port = static_cast<uint16_t>(std::clamp(s.serverPort(), 1, 65535));
  smtp.security = s.serverSecurity();
  smtp.tls.verify = s.checksCertificate();
  smtp.user = s.loginUser();
  smtp.timeout = std::chrono::milliseconds(
      static_cast<int64_t>(std::max(s.timeout, 1.0) * 1000.0));
  if (smtp.security == PhMailSecurity::None &&
      !PhIpAddress::isLoopbackHost(smtp.host))
    return refuse(std::format(
        "Security None sends the password and the mail in the clear: only "
        "for a server on this machine. Choose Tls or StartTls for {}.",
        smtp.host));
  if (s.oauth) {
    if (smtp.user.empty())
      return waitFor("Give the user: the account the OAuth2 sign-in is for.");
    const PhOAuth2Result token = s.oauth->accessToken();
    if (token.temporary) {
      why = token.error;
      return nullptr;
    }
    if (!token.ok) {
      // Asked again each retryInterval: the OAuth2 asset answers at once
      // until a person signs in.
      status().error(token.error);
      _impl->answerWaiting(token.error, true);
      return nullptr;
    }
    smtp.accessToken = token.token.accessToken;
  } else if (!smtp.user.empty()) {
    if (s.credential.empty())
      return waitFor(std::format("Name its secret (credential): the password, "
                                 "app password or API key of {}.",
                                 smtp.user));
    const auto secret = phSecret(s.credential);
    if (!secret)
      return refuse(phNoSecretMessage(s.credential));
    smtp.password = *secret;
  }
  if (s.sender().address.empty())
    return waitFor("Give from: the address it sends as.");

  _impl->clearRefusal();
  return std::make_unique<SenderDriver>(
      *_impl, status(), s, smtp,
      [this](const std::string &why) { refuseUntilChanged(why, {"test"}); });
}

std::chrono::milliseconds PhMailSenderResource::retryInterval() const {
  return std::chrono::seconds(3);
}

void PhMailSenderResource::onEnable() {
  {
    std::lock_guard lock(_impl->queueMutex);
    _impl->accepting = true;
    _impl->refused.clear();
  }
  PhDeviceResource::onEnable();
}

void PhMailSenderResource::onDisable() {
  {
    std::lock_guard lock(_impl->queueMutex);
    _impl->accepting = false;
    // A server that is slow to answer does not hold the stop.
    if (_impl->active)
      _impl->active->shutdown();
  }
  _impl->queueChanged.notify_all();
  PhDeviceResource::onDisable();
  _impl->answerWaiting("The mail sender is no longer in use: what waited to "
                       "be sent is not.",
                       false);
}

std::future<PhMailOutcome> PhMailSenderResource::submit(PhMailMessage message) {
  return _impl->push(std::move(message), refusedUntilChanged());
}

std::optional<PhMailAttachment>
PhMailSenderResource::attachmentFrom(const std::string &path,
                                     std::string &why) {
  // Only the project's and the user's folders: a script or a model asking for
  // /etc/passwd or ~/.ssh is refused.
  const bool inProject = path.starts_with(PhFilePath::AssetsPrefix) ||
                         path.starts_with(PhFilePath::ProjectPrefix) ||
                         path.starts_with(PhFilePath::UserPrefix);
  if (!inProject || path.find("..") != std::string::npos) {
    why = std::format("'{}' is not in the project or the user's folder "
                      "(assets://, project://, user://).",
                      path);
    return std::nullopt;
  }
  const auto resolved = PhFilePath::resolve(path);
  std::ifstream in(resolved, std::ios::binary);
  if (!in) {
    why = std::format("Cannot read '{}'.", path);
    return std::nullopt;
  }
  PhMailAttachment attachment;
  attachment.data.assign(std::istreambuf_iterator<char>(in), {});
  attachment.name = PhFilePath::toUtf8(resolved.filename());
  attachment.contentType = phContentTypeFor(attachment.name);
  return attachment;
}

namespace {

std::vector<PhMailAddress> addressesIn(const nlohmann::json &value) {
  std::vector<PhMailAddress> out;
  if (value.is_string())
    return phParseMailAddresses(value.get<std::string>());
  if (value.is_array())
    for (const auto &item : value)
      if (item.is_string())
        for (auto &address : phParseMailAddresses(item.get<std::string>()))
          out.push_back(std::move(address));
  return out;
}

} // namespace

std::string PhMailSenderResource::send(const std::string &to,
                                       const std::string &subject,
                                       const std::string &text) {
  return sendMessage(
      nlohmann::json{{"to", to}, {"subject", subject}, {"text", text}}.dump(
          -1, ' ', false, nlohmann::json::error_handler_t::replace));
}

std::string PhMailSenderResource::sendMessage(const std::string &json) {
  const nlohmann::json in = nlohmann::json::parse(json, nullptr, false);
  if (!in.is_object())
    return toJson(failure("Not a JSON object: give {\"to\": ..., \"subject\": "
                          "..., \"text\": ...}."));
  PhMailMessage message;
  const auto text = [&](const char *key) {
    const auto found = in.find(key);
    return found != in.end() && found->is_string() ? found->get<std::string>()
                                                   : std::string();
  };
  message.to = addressesIn(in.value("to", nlohmann::json()));
  message.cc = addressesIn(in.value("cc", nlohmann::json()));
  message.bcc = addressesIn(in.value("bcc", nlohmann::json()));
  message.replyTo = addressesIn(in.value("replyTo", nlohmann::json()));
  message.subject = text("subject");
  message.text = text("text");
  message.html = text("html");
  message.inReplyTo = text("inReplyTo");
  if (const auto references = in.find("references"); references != in.end()) {
    if (references->is_array()) {
      for (const auto &reference : *references)
        if (reference.is_string())
          message.references.push_back(reference.get<std::string>());
    } else if (references->is_string()) {
      message.references.push_back(references->get<std::string>());
    }
  }
  if (const auto attachments = in.find("attachments");
      attachments != in.end() && attachments->is_array()) {
    for (const auto &item : *attachments) {
      std::string why;
      if (item.is_string() || (item.is_object() && item.contains("path"))) {
        auto attachment =
            attachmentFrom(item.is_string() ? item.get<std::string>()
                                            : item.value("path", std::string()),
                           why);
        if (!attachment)
          return toJson(failure(why));
        if (item.is_object()) {
          attachment->name = item.value("name", attachment->name);
          attachment->contentType =
              item.value("contentType", attachment->contentType);
        }
        message.attachments.push_back(std::move(*attachment));
      } else if (item.is_object() && item.contains("data")) {
        const auto data = phBase64Decode(item.value("data", std::string()));
        if (!data)
          return toJson(failure("An attachment's data is not Base64."));
        PhMailAttachment attachment;
        attachment.name = item.value("name", std::string("attachment"));
        attachment.contentType =
            item.value("contentType", phContentTypeFor(attachment.name));
        attachment.data = *data;
        message.attachments.push_back(std::move(attachment));
      } else {
        return toJson(failure("An attachment is a path, or {\"name\", "
                              "\"data\" (Base64)}."));
      }
    }
  }

  enable();
  auto future = submit(std::move(message));
  PhMailOutcome outcome;
  if (future.wait_for(std::chrono::duration<double>(kLongestCallWait)) ==
      std::future_status::ready)
    outcome = future.get();
  else
    outcome = failure(std::format("No outcome in {:g} s.", kLongestCallWait));
  disable();
  return toJson(outcome);
}

std::string PhMailSenderResource::test() {
  // Asked by a person who may have fixed the secret: a refused login is
  // tried again.
  restartDriver();
  const PhMailAddress self = _impl->snapshot().sender();
  if (self.address.empty())
    return toJson(failure("Give from: the address it sends as (the test goes "
                          "there)."));
  return sendMessage(
      nlohmann::json{{"to", self.address},
                     {"subject", "A test from Phantom Studio"},
                     {"text", "A test from Phantom Studio: this mail sender "
                              "works."}}
          .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

// A setting it sends with: changing it opens it again, and tries a login that
// was refused.
#define PH_MAIL_SETTING(Type, Arg, Get, Set, field, name)                      \
  Type PhMailSenderResource::Get() const {                                     \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhMailSenderResource::Set(Arg value) {                                  \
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

#define PH_MAIL_TEXT(Get, Set, field, name)                                    \
  PH_MAIL_SETTING(std::string, const std::string &, Get, Set, field, name)

using Patterns = std::vector<std::string>;

PH_MAIL_SETTING(PhMailPreset, PhMailPreset, getPreset, setPreset, preset,
                "preset")
PH_MAIL_TEXT(getHost, setHost, host, "host")
PH_MAIL_SETTING(int, int, getPort, setPort, port, "port")
PH_MAIL_SETTING(PhMailSecurity, PhMailSecurity, getSecurity, setSecurity,
                security, "security")
PH_MAIL_SETTING(bool, bool, getVerifyCertificate, setVerifyCertificate,
                verifyCertificate, "verifyCertificate")
PH_MAIL_TEXT(getUser, setUser, user, "user")
PH_MAIL_TEXT(getCredential, setCredential, credential, "credential")

PhRef<PhOAuth2Resource> PhMailSenderResource::getOAuth() const {
  std::lock_guard lock(_impl->settingsMutex);
  return _impl->settings.oauth;
}
void PhMailSenderResource::setOAuth(PhRef<PhOAuth2Resource> oauth) {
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
PH_MAIL_TEXT(getFrom, setFrom, from, "from")
PH_MAIL_TEXT(getReplyTo, setReplyTo, replyTo, "replyTo")
PH_MAIL_SETTING(Patterns, const Patterns &, getAllowedRecipients,
                setAllowedRecipients, allowedRecipients, "allowedRecipients")
PH_MAIL_SETTING(int, int, getMaxPerMinute, setMaxPerMinute, maxPerMinute,
                "maxPerMinute")
PH_MAIL_SETTING(int, int, getMaxPerHour, setMaxPerHour, maxPerHour,
                "maxPerHour")
PH_MAIL_SETTING(double, double, getTimeout, setTimeout, timeout, "timeout")
PH_MAIL_SETTING(int, int, getRetries, setRetries, retries, "retries")
PH_MAIL_SETTING(double, double, getRetryDelay, setRetryDelay, retryDelay,
                "retryDelay")
PH_MAIL_SETTING(int, int, getQueueLimit, setQueueLimit, queueLimit,
                "queueLimit")

PH_REGISTRATION {
  // The rows a preset fills in are shown for Custom only.
  constexpr int kCustom = static_cast<int>(PhMailPreset::Custom);

  PhEnum<PhMailSecurity>("MailSecurity")
      .module("Resource")
      .value("Tls", PhMailSecurity::Tls)
      .value("StartTls", PhMailSecurity::StartTls)
      .value("None", PhMailSecurity::None);

  PhEnum<PhMailPreset>("MailPreset")
      .module("Resource")
      .value("Custom", PhMailPreset::Custom)
      .value("Gmail", PhMailPreset::Gmail)
      .value("Outlook", PhMailPreset::Outlook)
      .value("iCloud", PhMailPreset::ICloud)
      .value("Yahoo", PhMailPreset::Yahoo)
      .value("SendGrid", PhMailPreset::SendGrid)
      .value("Resend", PhMailPreset::Resend)
      .value("Mailgun", PhMailPreset::Mailgun)
      .value("Postmark", PhMailPreset::Postmark);

  PhType<PhMailSenderResource>("MailSenderResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::AssetIcon, "mail")
      .type_meta("label", std::string("Mail Sender"))
      .type_meta(PhMeta::Description,
                 "An SMTP server to send mail through: Gmail, a sending "
                 "service, any server. What is sent goes in order, is sent "
                 "again while the server is away, and never faster than "
                 "maxPerMinute and maxPerHour.")
      .property("preset", &PhMailSenderResource::getPreset,
                &PhMailSenderResource::setPreset)
      .meta(PhMeta::Description,
            "A service whose server is known (Gmail and iCloud want an app "
            "password; SendGrid and Resend an API key, their user fixed). "
            "Custom: give the host, port and security (Amazon SES, a "
            "company's server, a test server on this machine).")
      .property("host", &PhMailSenderResource::getHost,
                &PhMailSenderResource::setHost)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "The SMTP server: email-smtp.us-east-1.amazonaws.com.")
      .property("port", &PhMailSenderResource::getPort,
                &PhMailSenderResource::setPort)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "587 for StartTls, 465 for Tls; a test server's own (1025, "
            "3025).")
      .property("security", &PhMailSenderResource::getSecurity,
                &PhMailSenderResource::setSecurity)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "Tls from the start (465), StartTls after the greeting (587), or "
            "None: in the clear, for a server on this machine only.")
      .property("verifyCertificate",
                &PhMailSenderResource::getVerifyCertificate,
                &PhMailSenderResource::setVerifyCertificate)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "Whether the server's certificate is checked against this "
            "machine's authorities. Off for a company server with its own "
            "certificate, and the status says so while it is.")
      .property("user", &PhMailSenderResource::getUser,
                &PhMailSenderResource::setUser)
      .meta(PhMeta::Description,
            "Who it logs in as: the account (lobby@example.com). Empty: no "
            "login. SendGrid and Resend have their own.")
      .property("credential", &PhMailSenderResource::getCredential,
                &PhMailSenderResource::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret it logs in with (a password, an app "
            "password, an API key), which this machine's settings "
            "(Credentials) or the launch (--secret name=...) give. After "
            "fixing a refused one, press Test.")
      .property("oauth", &PhMailSenderResource::getOAuth,
                &PhMailSenderResource::setOAuth)
      .meta(PhMeta::Description,
            "An OAuth2 asset to log in with (XOAUTH2) instead of the "
            "credential: what Microsoft 365 wants, and Gmail without an app "
            "password. user defaults to the OAuth2 asset's.")
      .property("from", &PhMailSenderResource::getFrom,
                &PhMailSenderResource::setFrom)
      .meta(PhMeta::Description,
            "Who the mail is from: Lobby <lobby@example.com>. Empty: the "
            "user, when that is an address. A service sends only as "
            "addresses it knows.")
      .property("replyTo", &PhMailSenderResource::getReplyTo,
                &PhMailSenderResource::setReplyTo)
      .meta(PhMeta::Description,
            "Where answers go, when not to from: desk@example.com.")
      .property("allowedRecipients",
                &PhMailSenderResource::getAllowedRecipients,
                &PhMailSenderResource::setAllowedRecipients)
      .meta(PhMeta::Description,
            "Who it may send to: addresses, or *@example.com for a domain. "
            "Mail to anyone else fails without being sent. Empty: anyone "
            "(visitors). Give it when a script or a model sends.")
      .property("maxPerMinute", &PhMailSenderResource::getMaxPerMinute,
                &PhMailSenderResource::setMaxPerMinute)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "How many go in a minute at most; more wait their turn. A "
            "service stops an account that sends too fast.")
      .property("maxPerHour", &PhMailSenderResource::getMaxPerHour,
                &PhMailSenderResource::setMaxPerHour)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "How many go in an hour at most.")
      .property("timeout", &PhMailSenderResource::getTimeout,
                &PhMailSenderResource::setTimeout)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 300.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it waits for each answer of the server.")
      .property("retries", &PhMailSenderResource::getRetries,
                &PhMailSenderResource::setRetries)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "How many times one is sent again when the server did not take "
            "it for now (4xx, no connection). One it refused (5xx) is not.")
      .property("retryDelay", &PhMailSenderResource::getRetryDelay,
                &PhMailSenderResource::setRetryDelay)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 300.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "The wait before the first resend, doubled each time up to five "
            "minutes.")
      .property("queueLimit", &PhMailSenderResource::getQueueLimit,
                &PhMailSenderResource::setQueueLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "How many wait to be sent at most; past it the oldest are "
            "dropped. They wait in memory: what waits when the app stops is "
            "lost.")
      .method("send", &PhMailSenderResource::send)
      .params({"to", "subject", "text"})
      .meta(PhMeta::Description,
            "Sends a text mail to `to` (addresses, comma-separated) and waits "
            "for the outcome: JSON with ok, code, reply, error, refused and "
            "messageId.")
      .method("sendMessage", &PhMailSenderResource::sendMessage)
      .params({"json"})
      .meta(PhMeta::Description,
            "Sends a mail given as JSON: to, cc, bcc, replyTo (addresses or "
            "lists of them), subject, text, html, inReplyTo, references, and "
            "attachments (paths under assets://, project:// or user://, or "
            "{name, data (Base64), contentType}). Waits for the outcome, as "
            "send does.")
      .method("test", &PhMailSenderResource::test)
      .meta(PhMeta::Description,
            "Sends a test mail to its own from address and says how it went. "
            "A login it was refused is tried again.");
}
