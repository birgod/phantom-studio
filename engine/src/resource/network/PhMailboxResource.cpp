#include "resource/network/PhMailboxResource.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "network/PhImapClient.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>
#include <utility>

#include <nlohmann/json.hpp>

namespace {

using Clock = std::chrono::steady_clock;

// What recent() keeps, and of each text.
constexpr size_t kRecent = 20;
constexpr size_t kRecentText = 4096;
// Taken in one go before it looks again: a full inbox does not keep it from
// noticing that it should stop.
constexpr size_t kBatch = 10;
// Servers end an IDLE after 30 minutes (RFC 2177 asks clients to renew it
// within 29); it is renewed, and the folder searched, before that.
constexpr std::chrono::minutes kLongestIdle{25};

struct Server {
  const char *host;
  // Services that take an app password rather than the account's.
  bool appPassword;
};

const Server *serverOf(PhMailboxPreset preset) {
  static const Server kGmail{"imap.gmail.com", true};
  static const Server kOutlook{"outlook.office365.com", false};
  static const Server kICloud{"imap.mail.me.com", true};
  static const Server kYahoo{"imap.mail.yahoo.com", true};
  switch (preset) {
  case PhMailboxPreset::Gmail:
    return &kGmail;
  case PhMailboxPreset::Outlook:
    return &kOutlook;
  case PhMailboxPreset::ICloud:
    return &kICloud;
  case PhMailboxPreset::Yahoo:
    return &kYahoo;
  case PhMailboxPreset::Custom:
    break;
  }
  return nullptr;
}

struct Settings {
  PhMailboxPreset preset = PhMailboxPreset::Custom;
  std::string host;
  int port = 993;
  PhMailSecurity security = PhMailSecurity::Tls;
  bool verifyCertificate = true;
  std::string user;
  std::string credential;
  std::string folder = "INBOX";
  PhMailTake take = PhMailTake::Unseen;
  PhMailAfterTaking afterTaking = PhMailAfterTaking::MarkSeen;
  std::string moveTo = "Processed";
  double pollInterval = 60.0;
  int maxSize = 10 * 1024 * 1024;
  std::string saveAttachments;
  std::vector<std::string> allowedSenders;
  int queueLimit = 100;
  double timeout = 30.0;
};

bool isLoopback(const std::string &host) {
  return host == "localhost" || host == "::1" || host.starts_with("127.");
}

std::string noSecret(const std::string &name) {
  return std::format("No secret '{}' on this machine: set it in the settings "
                     "(Credentials) or give --secret {}=...",
                     name, name);
}

// What connecting needs, or what is missing: a step still to take (`step`,
// for the person) or a setting that cannot work (`error`).
struct Prepared {
  PhImapClient::Settings imap;
  std::string step;
  std::string error;
};

Prepared prepare(const Settings &s) {
  Prepared out;
  const Server *server = serverOf(s.preset);
  auto &imap = out.imap;
  imap.host = server ? server->host : s.host;
  if (imap.host.empty()) {
    out.step = "Give the IMAP server's host, or choose a preset.";
    return out;
  }
  imap.port =
      static_cast<uint16_t>(std::clamp(server ? 993 : s.port, 1, 65535));
  imap.security = server ? PhMailSecurity::Tls : s.security;
  imap.tls.verify = server != nullptr || s.verifyCertificate;
  imap.user = s.user;
  imap.timeout = std::chrono::milliseconds(
      static_cast<int64_t>(std::max(s.timeout, 1.0) * 1000.0));
  if (imap.security == PhMailSecurity::None && !isLoopback(imap.host)) {
    out.error = std::format(
        "Security None sends the password and the mail in the clear: only "
        "for a server on this machine. Choose Tls or StartTls for {}.",
        imap.host);
    return out;
  }
  if (imap.user.empty()) {
    out.step = "Give the user it logs in as.";
    return out;
  }
  if (s.credential.empty()) {
    out.step = std::format("Name its secret (credential): the password or "
                           "app password of {}.",
                           imap.user);
    return out;
  }
  const auto secret = phSecret(s.credential);
  if (!secret) {
    out.error = noSecret(s.credential);
    return out;
  }
  imap.password = *secret;
  if (s.folder.empty())
    out.step = "Give the folder to watch (INBOX).";
  else if (s.afterTaking == PhMailAfterTaking::Move && s.moveTo.empty())
    out.step = "Give moveTo: the folder taken messages go to.";
  return out;
}

// Why a login or a certificate failed, said so a person can fix it.
std::string refusal(const Settings &s, const PhImapClient::Result &result) {
  if (!result.authFailed)
    return result.error;
  const Server *server = serverOf(s.preset);
  return std::format("{} -- check the secret '{}'{}.", result.error,
                     s.credential,
                     server && server->appPassword
                         ? " (this service wants an app password, not the "
                           "account's)"
                         : "");
}

// A file name that stays in its folder and works on every system.
std::string safeName(std::string name) {
  if (const size_t slash = name.find_last_of("/\\"); slash != std::string::npos)
    name.erase(0, slash + 1);
  std::string out;
  for (const char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F ||
        std::string_view("<>:\"|?*").find(c) != std::string_view::npos)
      out.push_back('_');
    else
      out.push_back(c);
  }
  while (!out.empty() && (out.front() == '.' || out.front() == ' '))
    out.erase(0, 1);
  while (!out.empty() && (out.back() == '.' || out.back() == ' '))
    out.pop_back();
  if (out.empty())
    out = "attachment";
  // Names Windows keeps for devices, with any extension.
  const std::string stem = PhString::toUpper(out.substr(0, out.find('.')));
  static const std::vector<std::string> kDevices = {"CON", "PRN", "AUX", "NUL"};
  if (std::ranges::find(kDevices, stem) != kDevices.end() ||
      ((stem.starts_with("COM") || stem.starts_with("LPT")) &&
       stem.size() == 4 && std::isdigit(static_cast<unsigned char>(stem[3]))))
    out = "_" + out;
  // Most file systems take 255 bytes; room is left for "-2".
  constexpr size_t kLongest = 200;
  if (out.size() > kLongest) {
    const size_t dot = out.rfind('.');
    std::string extension = dot != std::string::npos && out.size() - dot <= 16
                                ? out.substr(dot)
                                : std::string();
    size_t end = kLongest - extension.size();
    while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80)
      --end;
    out = out.substr(0, end) + extension;
  }
  return out;
}

} // namespace

std::string PhReceivedMail::json(size_t textLimit) const {
  auto out = nlohmann::json::parse(phMailJson(message, textLimit));
  out["folder"] = folder;
  out["uid"] = uid;
  out["size"] = size;
  out["truncated"] = truncated;
  out["authenticated"] = authenticated;
  auto &attachments = out["attachments"];
  for (size_t i = 0; i < attachments.size() && i < savedAs.size(); ++i)
    if (!savedAs[i].empty())
      attachments[i]["path"] = savedAs[i];
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool PhMailFilter::wants(const PhReceivedMail &mail) const {
  if (!from.empty() && !phMailAddressMatches(from, mail.message.from.address))
    return false;
  return subjectContains.empty() ||
         PhString::toLower(mail.message.subject)
                 .find(PhString::toLower(subjectContains)) != std::string::npos;
}

struct PhMailListener::Inbox {
  PhMailFilter filter;
  std::mutex mutex;
  std::deque<std::shared_ptr<const PhReceivedMail>> arrived;
};

struct PhMailboxResource::Impl {
  mutable std::mutex settingsMutex;
  Settings settings;
  PhSignal<PhReceivedMail> receivedSignal;

  mutable std::mutex mutex; // all below
  std::vector<std::weak_ptr<PhMailListener::Inbox>> inboxes;
  std::deque<std::string> recent;
  int dropped = 0;
  // A refusal no try fixes (the login, the certificate): kept until a
  // setting changes or test() asks again, so a wrong password is not tried
  // over and over (a server locks an account for that).
  std::string configRefusal;
  // Where it got to, kept while the connection comes and goes: what it took
  // is not taken again, and with New what came meanwhile is not lost. For
  // the folder of `stateKey`, while its UIDVALIDITY stays.
  std::string stateKey;
  uint32_t uidValidity = 0;
  uint32_t lastUid = 0;
  // The connection in use, stopped by onDisable.
  PhImapClient *active = nullptr;
  // Being stopped: a connection that fails then is not news.
  std::atomic<bool> stopping{false};

  Settings snapshot() const {
    std::lock_guard lock(settingsMutex);
    return settings;
  }

  void remember(std::string entry) {
    recent.push_back(std::move(entry));
    while (recent.size() > kRecent)
      recent.pop_front();
  }
};

namespace {

// Watches the folder on the asset's thread: IDLE where the server has it,
// else a search every pollInterval. Each search takes what is past the last
// UID taken.
class MailboxDriver final : public PhDeviceResource::Driver {
public:
  MailboxDriver(std::shared_ptr<PhMailboxResource::Impl> impl, PhStatus &status,
                Settings settings, std::unique_ptr<PhImapClient> client,
                bool verified)
      : _impl(std::move(impl)), _status(status), _settings(std::move(settings)),
        _client(std::move(client)), _idle(_client->has("IDLE")),
        _verified(verified) {}

  ~MailboxDriver() override {
    {
      std::lock_guard lock(_impl->mutex);
      if (_impl->active == _client.get())
        _impl->active = nullptr;
    }
    _client->close();
  }

  std::string describe() const override {
    return _idle ? std::format("Watching {} of {} (IDLE)", _settings.folder,
                               _settings.user)
                 : std::format("Watching {} of {} every {:g} s (no IDLE)",
                               _settings.folder, _settings.user,
                               _settings.pollInterval);
  }

  void reportFine() {
    if (_verified)
      _status.ok(describe(), {"test"});
    else
      _status.warning(describe() + ": its certificate is not checked",
                      {"test"});
  }

  bool pump(std::chrono::milliseconds budget) override {
    // Here, not on opening: what opened it says "running" after that.
    if (!std::exchange(_reported, true))
      reportFine();
    const auto now = Clock::now();
    if (_check) {
      if (_client->idling())
        if (const auto r = _client->idleDone(); !r.ok)
          return lose(r);
      if (!check())
        return false;
      _nextPoll = Clock::now() + std::chrono::duration_cast<Clock::duration>(
                                     std::chrono::duration<double>(std::max(
                                         _settings.pollInterval, 1.0)));
      return true;
    }
    if (_idle) {
      if (!_client->idling()) {
        if (const auto r = _client->idleStart(); !r.ok)
          return lose(r);
        _idleSince = now;
      }
      bool arrived = false;
      if (const auto r = _client->idleWait(budget, arrived); !r.ok)
        return lose(r);
      // Also when the server ended the wait itself: what it had to say is
      // looked for.
      _check = arrived || !_client->idling() ||
               Clock::now() - _idleSince > kLongestIdle;
      return true;
    }
    if (now >= _nextPoll) {
      _check = true;
      return true;
    }
    std::this_thread::sleep_for(
        std::min<Clock::duration>(budget, _nextPoll - now));
    return true;
  }

private:
  bool lose(const PhImapClient::Result &result) {
    // Stopped by onDisable: not a failure to report or open again for, and
    // the stop comes before the next turn.
    if (_impl->stopping) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      return true;
    }
    _status.error(result.error);
    PH_LOG_WARN("Mail: {}", result.error);
    return false;
  }

  uint32_t lastUid() const {
    std::lock_guard lock(_impl->mutex);
    return _impl->lastUid;
  }
  void setLastUid(uint32_t uid) {
    std::lock_guard lock(_impl->mutex);
    _impl->lastUid = std::max(_impl->lastUid, uid);
  }

  // Takes what is new; false when the connection is lost.
  bool check() {
    const uint32_t last = lastUid();
    const std::string criteria =
        (_settings.take == PhMailTake::Unseen ? "UNSEEN " : "") +
        std::format("UID {}:*", last + 1);
    std::vector<uint32_t> uids;
    if (const auto r = _client->search(criteria, uids); !r.ok)
      return lose(r);
    // "n:*" names the last message even when n is past it.
    std::erase_if(uids, [&](uint32_t uid) { return uid <= last; });
    _check = uids.size() > kBatch;
    if (uids.size() > kBatch)
      uids.resize(kBatch);
    for (const uint32_t uid : uids)
      if (!take(uid))
        return false;
    return true;
  }

  bool take(uint32_t uid) {
    PhImapClient::Fetched fetched;
    if (const auto r = _client->fetch(
            uid, static_cast<uint64_t>(std::max(_settings.maxSize, 1)),
            fetched);
        !r.ok)
      return lose(r);
    if (fetched.uid == 0) { // gone meanwhile
      setLastUid(uid);
      return true;
    }
    auto mail = std::make_shared<PhReceivedMail>();
    mail->message = phReadMime(fetched.raw);
    mail->folder = _settings.folder;
    mail->uid = uid;
    mail->size = fetched.size;
    mail->truncated = !fetched.whole;
    mail->authenticated = phMailAuthenticated(mail->message);

    if (!_settings.allowedSenders.empty() &&
        !phMailAddressMatches(_settings.allowedSenders,
                              mail->message.from.address)) {
      // Left as it is, for a person to see.
      auto entry = nlohmann::json::parse(mail->json(kRecentText));
      entry["refused"] = "Not in allowedSenders: left in the folder.";
      {
        std::lock_guard lock(_impl->mutex);
        _impl->remember(entry.dump(-1, ' ', false,
                                   nlohmann::json::error_handler_t::replace));
      }
      PH_LOG_INFO("Mail: left a message from {} (not in allowedSenders)",
                  mail->message.from.address);
      setLastUid(uid);
      return true;
    }

    save(*mail);
    deliver(mail);
    // Taken: not again, whatever becomes of it on the server.
    setLastUid(uid);

    PhImapClient::Result after;
    after.ok = true;
    if (_settings.afterTaking == PhMailAfterTaking::MarkSeen)
      after = _client->markSeen(uid);
    else if (_settings.afterTaking == PhMailAfterTaking::Move)
      after = _client->move(uid, _settings.moveTo);
    if (!after.ok) {
      if (!_client->isOpen())
        return lose(after);
      _status.warning(after.error, {"test"});
      PH_LOG_WARN("Mail: {}", after.error);
    }
    return true;
  }

  void save(PhReceivedMail &mail) {
    mail.savedAs.assign(mail.message.attachments.size(), std::string());
    if (_settings.saveAttachments.empty() || mail.message.attachments.empty())
      return;
    std::string base = _settings.saveAttachments;
    while (!base.empty() && (base.back() == '/' || base.back() == '\\'))
      base.pop_back();
    const auto folder = PhFilePath::resolve(base);
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) {
      _status.warning(std::format("Cannot make {}: {}", base, error.message()),
                      {"test"});
      return;
    }
    for (size_t i = 0; i < mail.message.attachments.size(); ++i) {
      const auto &attachment = mail.message.attachments[i];
      const std::string name = safeName(attachment.name);
      const size_t dot = name.rfind('.');
      const std::string stem =
          dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
      const std::string extension =
          dot == std::string::npos || dot == 0 ? "" : name.substr(dot);
      std::string chosen = name;
      for (int n = 2;
           std::filesystem::exists(folder / PhFilePath::fromUtf8(chosen)); ++n)
        chosen = std::format("{}-{}{}", stem, n, extension);
      std::ofstream out(folder / PhFilePath::fromUtf8(chosen),
                        std::ios::binary);
      out.write(attachment.data.data(),
                static_cast<std::streamsize>(attachment.data.size()));
      if (!out) {
        _status.warning(std::format("Cannot write {} in {}", chosen, base),
                        {"test"});
        continue;
      }
      mail.savedAs[i] = base + "/" + chosen;
    }
  }

  void deliver(const std::shared_ptr<PhReceivedMail> &mail) {
    const auto limit = static_cast<size_t>(std::max(_settings.queueLimit, 1));
    int dropped = 0;
    {
      std::lock_guard lock(_impl->mutex);
      _impl->remember(mail->json(kRecentText));
      std::erase_if(_impl->inboxes,
                    [](const auto &weak) { return weak.expired(); });
      for (const auto &weak : _impl->inboxes) {
        const auto inbox = weak.lock();
        if (!inbox || !inbox->filter.wants(*mail))
          continue;
        std::lock_guard inboxLock(inbox->mutex);
        inbox->arrived.push_back(mail);
        while (inbox->arrived.size() > limit) {
          inbox->arrived.pop_front();
          ++_impl->dropped;
        }
      }
      dropped = _impl->dropped;
    }
    if (dropped > _dropped) {
      _dropped = dropped;
      _status.warning(std::format("{}; {} dropped: nothing took them in time "
                                  "(queueLimit)",
                                  describe(), dropped),
                      {"test"});
    }
    if (!_impl->receivedSignal.empty())
      PhEngine::getInstance().post(
          [impl = _impl, mail] { impl->receivedSignal.notify(*mail); });
  }

  std::shared_ptr<PhMailboxResource::Impl> _impl;
  PhStatus &_status;
  Settings _settings;
  std::unique_ptr<PhImapClient> _client;
  bool _idle = false;
  bool _verified = true;
  bool _reported = false;
  // A search is due: on opening, when the server says something came, and
  // every pollInterval without IDLE.
  bool _check = true;
  Clock::time_point _idleSince{};
  Clock::time_point _nextPoll{};
  int _dropped = 0;
};

} // namespace

PhMailListener::PhMailListener(std::shared_ptr<PhMailboxResource::Impl> impl,
                               std::shared_ptr<Inbox> inbox)
    : _impl(std::move(impl)), _inbox(std::move(inbox)) {}

PhMailListener::~PhMailListener() {
  std::lock_guard lock(_impl->mutex);
  std::erase_if(_impl->inboxes, [&](const auto &weak) {
    const auto inbox = weak.lock();
    return !inbox || inbox == _inbox;
  });
}

std::vector<std::shared_ptr<const PhReceivedMail>> PhMailListener::take() {
  std::lock_guard lock(_inbox->mutex);
  std::vector<std::shared_ptr<const PhReceivedMail>> taken(
      _inbox->arrived.begin(), _inbox->arrived.end());
  _inbox->arrived.clear();
  return taken;
}

PhMailboxResource::PhMailboxResource() : _impl(std::make_shared<Impl>()) {}

PhMailboxResource::~PhMailboxResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhMailboxResource::openDriver(std::string &why) {
  const Settings s = _impl->snapshot();
  Prepared prepared = prepare(s);
  if (!prepared.step.empty()) {
    status().info(prepared.step);
    return nullptr;
  }
  if (!prepared.error.empty()) {
    why = prepared.error;
    return nullptr;
  }
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->configRefusal.empty()) {
      // Said already, when it was refused: not again every retry.
      status().error(_impl->configRefusal, {"test"});
      return nullptr;
    }
  }

  auto client = std::make_unique<PhImapClient>();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->active = client.get();
    _impl->stopping = false;
  }
  const auto letGo = [&] {
    std::lock_guard lock(_impl->mutex);
    _impl->active = nullptr;
  };
  PhImapClient::Result result = client->open(prepared.imap);
  if (!result.ok) {
    letGo();
    if (result.authFailed || !result.temporary) {
      const std::string kept = refusal(s, result);
      {
        std::lock_guard lock(_impl->mutex);
        _impl->configRefusal = kept;
      }
      status().error(kept, {"test"});
      PH_LOG_ERROR("Mail: {}", kept);
      return nullptr;
    }
    why = result.error;
    return nullptr;
  }
  PhImapClient::Folder folder;
  result = client->select(s.folder, folder);
  if (!result.ok) {
    letGo();
    why = result.error;
    return nullptr;
  }

  const std::string key = std::format("{}|{}|{}|{}", prepared.imap.host, s.user,
                                      s.folder, static_cast<int>(s.take));
  bool fresh;
  {
    std::lock_guard lock(_impl->mutex);
    fresh = _impl->stateKey != key || _impl->uidValidity != folder.uidValidity;
    if (fresh) {
      _impl->stateKey = key;
      _impl->uidValidity = folder.uidValidity;
      _impl->lastUid = 0;
    }
  }
  if (fresh && s.take == PhMailTake::New) {
    // What is there already is not new.
    uint32_t last = folder.uidNext > 0 ? folder.uidNext - 1 : 0;
    if (folder.uidNext == 0) {
      std::vector<uint32_t> uids;
      if (result = client->search("ALL", uids); !result.ok) {
        letGo();
        why = result.error;
        return nullptr;
      }
      last = uids.empty() ? 0 : uids.back();
    }
    std::lock_guard lock(_impl->mutex);
    _impl->lastUid = last;
  }

  return std::make_unique<MailboxDriver>(_impl, status(), s, std::move(client),
                                         prepared.imap.tls.verify ||
                                             prepared.imap.security ==
                                                 PhMailSecurity::None);
}

std::chrono::milliseconds PhMailboxResource::retryInterval() const {
  return std::chrono::seconds(3);
}

void PhMailboxResource::onDisable() {
  {
    std::lock_guard lock(_impl->mutex);
    // A server slow to answer, or an IDLE, does not hold the stop.
    _impl->stopping = true;
    if (_impl->active)
      _impl->active->shutdown();
  }
  PhDeviceResource::onDisable();
}

std::string PhMailboxResource::recent() const {
  std::lock_guard lock(_impl->mutex);
  std::string out = "[";
  for (const auto &entry : _impl->recent) {
    if (out.size() > 1)
      out += ',';
    out += entry;
  }
  return out + "]";
}

std::string PhMailboxResource::test() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->configRefusal.clear();
  }
  const Settings s = _impl->snapshot();
  nlohmann::json out = {{"ok", false}};
  const auto answer = [&](const std::string &why) {
    if (!why.empty())
      out["error"] = why;
    return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  };
  const Prepared prepared = prepare(s);
  if (!prepared.step.empty() || !prepared.error.empty())
    return answer(prepared.step.empty() ? prepared.error : prepared.step);

  PhImapClient client;
  PhImapClient::Result result = client.open(prepared.imap);
  if (!result.ok) {
    if (result.authFailed || !result.temporary) {
      std::lock_guard lock(_impl->mutex);
      _impl->configRefusal = refusal(s, result);
    }
    return answer(refusal(s, result));
  }
  PhImapClient::Folder folder;
  if (result = client.select(s.folder, folder); !result.ok)
    return answer(result.error);
  std::vector<uint32_t> unseen;
  if (result = client.search("UNSEEN", unseen); !result.ok)
    return answer(result.error);
  out["ok"] = true;
  out["messages"] = folder.exists;
  out["unseen"] = unseen.size();
  out["idle"] = client.has("IDLE");
  client.close();
  // A driver waiting out a refusal tries now.
  restartDriver();
  return answer("");
}

std::unique_ptr<PhMailListener> PhMailboxResource::listen(PhMailFilter filter) {
  auto inbox = std::make_shared<PhMailListener::Inbox>();
  inbox->filter = std::move(filter);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inboxes.push_back(inbox);
  }
  return std::make_unique<PhMailListener>(_impl, std::move(inbox));
}

PhSignal<PhReceivedMail> &PhMailboxResource::received() {
  return _impl->receivedSignal;
}

// A setting it watches with: changing it opens it again, and tries a login
// that was refused.
#define PH_MAILBOX_SETTING(Type, Arg, Get, Set, field, name)                   \
  Type PhMailboxResource::Get() const {                                        \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhMailboxResource::Set(Arg value) {                                     \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->configRefusal.clear();                                            \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

#define PH_MAILBOX_TEXT(Get, Set, field, name)                                 \
  PH_MAILBOX_SETTING(std::string, const std::string &, Get, Set, field, name)

using Patterns = std::vector<std::string>;

PH_MAILBOX_SETTING(PhMailboxPreset, PhMailboxPreset, getPreset, setPreset,
                   preset, "preset")
PH_MAILBOX_TEXT(getHost, setHost, host, "host")
PH_MAILBOX_SETTING(int, int, getPort, setPort, port, "port")
PH_MAILBOX_SETTING(PhMailSecurity, PhMailSecurity, getSecurity, setSecurity,
                   security, "security")
PH_MAILBOX_SETTING(bool, bool, getVerifyCertificate, setVerifyCertificate,
                   verifyCertificate, "verifyCertificate")
PH_MAILBOX_TEXT(getUser, setUser, user, "user")
PH_MAILBOX_TEXT(getCredential, setCredential, credential, "credential")
PH_MAILBOX_TEXT(getFolder, setFolder, folder, "folder")
PH_MAILBOX_SETTING(PhMailTake, PhMailTake, getTake, setTake, take, "take")
PH_MAILBOX_SETTING(PhMailAfterTaking, PhMailAfterTaking, getAfterTaking,
                   setAfterTaking, afterTaking, "afterTaking")
PH_MAILBOX_TEXT(getMoveTo, setMoveTo, moveTo, "moveTo")
PH_MAILBOX_SETTING(double, double, getPollInterval, setPollInterval,
                   pollInterval, "pollInterval")
PH_MAILBOX_SETTING(int, int, getMaxSize, setMaxSize, maxSize, "maxSize")
PH_MAILBOX_TEXT(getSaveAttachments, setSaveAttachments, saveAttachments,
                "saveAttachments")
PH_MAILBOX_SETTING(Patterns, const Patterns &, getAllowedSenders,
                   setAllowedSenders, allowedSenders, "allowedSenders")
PH_MAILBOX_SETTING(int, int, getQueueLimit, setQueueLimit, queueLimit,
                   "queueLimit")
PH_MAILBOX_SETTING(double, double, getTimeout, setTimeout, timeout, "timeout")

PH_REGISTRATION {
  // The rows a preset fills in are shown for Custom only.
  constexpr int kCustom = static_cast<int>(PhMailboxPreset::Custom);
  constexpr int kMove = static_cast<int>(PhMailAfterTaking::Move);

  PhEnum<PhMailboxPreset>("MailboxPreset")
      .module("Resource")
      .value("Custom", PhMailboxPreset::Custom)
      .value("Gmail", PhMailboxPreset::Gmail)
      .value("Outlook", PhMailboxPreset::Outlook)
      .value("iCloud", PhMailboxPreset::ICloud)
      .value("Yahoo", PhMailboxPreset::Yahoo);

  PhEnum<PhMailTake>("MailTake")
      .module("Resource")
      .value("Unseen", PhMailTake::Unseen)
      .value("New", PhMailTake::New);

  PhEnum<PhMailAfterTaking>("MailAfterTaking")
      .module("Resource")
      .value("MarkSeen", PhMailAfterTaking::MarkSeen)
      .value("Move", PhMailAfterTaking::Move)
      .value("Leave", PhMailAfterTaking::Leave);

  PhType<PhReceivedMail>("ReceivedMail")
      .module("Resource")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "One message a Mailbox took: who it is from, its subject "
                 "and text, and the whole as JSON (data).")
      .readonly_property(
          "from",
          [](const PhReceivedMail &m) { return m.message.from.toString(); })
      .readonly_property(
          "subject", [](const PhReceivedMail &m) { return m.message.subject; })
      .readonly_property("text",
                         [](const PhReceivedMail &m) { return m.message.text; })
      .readonly_property(
          "messageId",
          [](const PhReceivedMail &m) { return m.message.messageId; })
      .readonly_property(
          "authenticated",
          [](const PhReceivedMail &m) { return m.authenticated; })
      .readonly_property("data",
                         [](const PhReceivedMail &m) { return m.json(); });

  PhType<PhMailboxResource>("MailboxResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::AssetIcon, "mailbox")
      .type_meta("label", std::string("Mailbox"))
      .type_meta(PhMeta::Description,
                 "A mailbox to take mail from over IMAP -- Gmail, any server: "
                 "while something uses it (a Mail Receive node) it watches a "
                 "folder and hands each message on. By default it takes "
                 "unread ones and marks them read: give it an account of its "
                 "own, not one a person reads.")
      .property("preset", &PhMailboxResource::getPreset,
                &PhMailboxResource::setPreset)
      .meta(PhMeta::Description,
            "A service whose server is known (Gmail, iCloud and Yahoo want "
            "an app password). Custom: give the host, port and security.")
      .property("host", &PhMailboxResource::getHost,
                &PhMailboxResource::setHost)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description, "The IMAP server: imap.example.com.")
      .property("port", &PhMailboxResource::getPort,
                &PhMailboxResource::setPort)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "993 for Tls, 143 for StartTls; a test server's own (3143).")
      .property("security", &PhMailboxResource::getSecurity,
                &PhMailboxResource::setSecurity)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "Tls from the start (993), StartTls after the greeting (143), or "
            "None: in the clear, for a server on this machine only.")
      .property("verifyCertificate", &PhMailboxResource::getVerifyCertificate,
                &PhMailboxResource::setVerifyCertificate)
      .meta(PhMeta::EditorVisibleWhen, "preset")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "Whether the server's certificate is checked against this "
            "machine's authorities. Off for a company server with its own "
            "certificate, and the status says so while it is.")
      .property("user", &PhMailboxResource::getUser,
                &PhMailboxResource::setUser)
      .meta(PhMeta::Description,
            "Who it logs in as: the account (lobby@example.com).")
      .property("credential", &PhMailboxResource::getCredential,
                &PhMailboxResource::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret it logs in with (a password, an app "
            "password), which this machine's settings (Credentials) or the "
            "launch (--secret name=...) give. A Mail Sender may name the "
            "same one. After fixing a refused one, press Test.")
      .property("folder", &PhMailboxResource::getFolder,
                &PhMailboxResource::setFolder)
      .meta(PhMeta::Description,
            "The folder it watches: INBOX, or another by its name "
            "(Orders, [Gmail]/All Mail).")
      .property("take", &PhMailboxResource::getTake,
                &PhMailboxResource::setTake)
      .meta(PhMeta::Description,
            "Unseen: the unread ones, those that came while it was stopped "
            "too. New: only what arrives while it is in use, the mailbox "
            "left as it is (what comes while it is stopped is not taken).")
      .property("afterTaking", &PhMailboxResource::getAfterTaking,
                &PhMailboxResource::setAfterTaking)
      .meta(PhMeta::Description,
            "What becomes of a message taken: MarkSeen (read, so not taken "
            "again), Move (to moveTo), or Leave.")
      .property("moveTo", &PhMailboxResource::getMoveTo,
                &PhMailboxResource::setMoveTo)
      .meta(PhMeta::EditorVisibleWhen, "afterTaking")
      .meta(PhMeta::EditorVisibleEquals, kMove)
      .meta(PhMeta::Description,
            "Move: the folder taken messages go to, made when missing.")
      .property("pollInterval", &PhMailboxResource::getPollInterval,
                &PhMailboxResource::setPollInterval)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How often it looks, on a server that cannot say when mail comes "
            "(no IDLE). Gmail, Outlook and iCloud say it at once.")
      .property("maxSize", &PhMailboxResource::getMaxSize,
                &PhMailboxResource::setMaxSize)
      .meta(PhMeta::Min, 1024)
      .meta(PhMeta::Unit, "B")
      .meta(PhMeta::Description,
            "A larger message is taken with its header alone: no text, no "
            "attachments.")
      .property("saveAttachments", &PhMailboxResource::getSaveAttachments,
                &PhMailboxResource::setSaveAttachments)
      .meta(PhMeta::Description,
            "A folder to save attachments in (user://mail): each message's "
            "attachments then say where. Empty: not saved. Outside the "
            "project, as what is in it is exported with it.")
      .property("allowedSenders", &PhMailboxResource::getAllowedSenders,
                &PhMailboxResource::setAllowedSenders)
      .meta(PhMeta::Description,
            "Who it takes mail from: addresses, or *@example.com for a "
            "domain; other mail is left in the folder. Empty: anyone. "
            "Anyone can write any From: where it matters, look at "
            "authenticated too.")
      .property("queueLimit", &PhMailboxResource::getQueueLimit,
                &PhMailboxResource::setQueueLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "How many messages wait for a listener at most; past it the "
            "oldest are dropped.")
      .property("timeout", &PhMailboxResource::getTimeout,
                &PhMailboxResource::setTimeout)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 300.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it waits for each answer of the server.")
      .method("recent", &PhMailboxResource::recent)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The last 20 messages taken, and those let be with why, as a "
            "JSON array (text cut to 4 KiB): what came, to write a JSON Get "
            "path for.")
      .method("test", &PhMailboxResource::test)
      .meta(PhMeta::Description,
            "Logs in and opens the folder, and says how it went: ok, error, "
            "messages and unseen. A login it was refused is tried again.")
      .signal("received", &PhMailboxResource::received);
}
