#include "PhHomeAssistantResource.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <graph/PhGraphValue.hpp>
#include <network/PhMdns.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhRetry.hpp>
#include <network/PhWebSocket.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhCredentialSettings.hpp>
#include "PhHomeAssistantLogin.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;
using Is = PhHomeAssistantAnswer::Is;

// For what is still to be sent as it leaves.
constexpr auto kGoodbye = 1s;
constexpr auto kLongestRetry = 30s;
// A connection that lasted this long was a good one: the next try after it is
// soon again.
constexpr auto kLasted = 10s;
// As it starts, Home Assistant adds its actions by the hundred: they are asked
// for once that is over.
constexpr auto kSettled = 2s;
// How long others are looked for, and how soon again.
constexpr auto kSearch = 1s;
constexpr auto kSearchAgain = 5s;
constexpr size_t kMostWaiting = 1000; // messages to send
constexpr size_t kInboxLimit = 1000;  // news to take
// For a person to sign in, with a password to look up.
constexpr auto kSignIn = 5min;

constexpr const char *kNotConnected = "Not connected to Home Assistant.";
constexpr const char *kSigningIn =
    "Waiting for the sign-in to Home Assistant in the browser.";

// A line of a dropdown's own.
std::string optionLine(const std::string &id, std::string name) {
  std::ranges::replace_if(
      name, [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
  return name.empty() || name == id
             ? id + "\n"
             : std::format("{}\t{} ({})\n", id, name, id);
}

// Types of events many homes have. There are more, and Home Assistant does not
// list them.
constexpr std::pair<const char *, const char *> kEvents[] = {
    {"tag_scanned", "Tag scanned"},
    {"mobile_app_notification_action", "Notification on a phone answered"},
    {"zha_event", "Zigbee remote (ZHA)"},
    {"deconz_event", "Zigbee remote (deCONZ)"},
    {"hue_event", "Hue remote"},
    {"automation_triggered", "Automation triggered"},
    {"script_started", "Script started"}};

// As Home Assistant spells it: entities in lower case, types as they are.
std::string eventId(const std::string &event) {
  const std::string id(PhString::trim(event));
  const std::string entity = PhString::toLower(id);
  return phHomeAssistantIsEventEntity(entity) ? entity : id;
}

} // namespace

struct PhHomeAssistantResource::Impl {
  struct Settings {
    std::string url = "http://homeassistant.local:8123";
    std::string credential;
    bool verifyCertificate = true;
    std::string caFile;

    PhHomeAssistantServer server() const {
      return {phHomeAssistantAddress(url), verifyCertificate,
              caFile.empty() ? std::string()
                             : PhFilePath::resolveString(caFile)};
    }
  };
  // The token a sign-in gave, used until the secret, which is written later and
  // on another thread, is no longer what it was `before`.
  struct Fresh {
    std::string credential;
    std::string before;
    std::string token;
  };
  struct Waiting {
    std::string action;
    // Of one nobody waits for: what goes wrong is logged.
    bool isForgotten = false;
    std::optional<PhHomeAssistantAnswer> answer;
  };

  std::atomic<int> attempts = 0; // that failed, or did not last
  std::atomic<bool> allowsSecurity = false;
  PhHomeAssistantInboxes inboxes;

  mutable std::mutex mutex;
  std::condition_variable wake;         // the writer
  std::condition_variable_any answered; // who waits for an answer
  Settings settings;
  std::chrono::milliseconds quiet = 20s;
  std::chrono::milliseconds patience = 10s;
  bool inUse = false;
  PhWebSocket *opening = nullptr; // to be interrupted by a stop or a change
  uint64_t reconnects = 0;        // asked for
  bool isSigningIn = false;
  std::string signInError; // of the last one
  Fresh fresh;

  std::string version;
  bool connected = false;
  int lastId = 0;
  std::deque<std::string> queue;
  std::map<int, Waiting> waiting; // by the message's id
  PhHomeAssistantStates states;
  bool heardAll = false; // the entities, on this connection
  std::map<std::string, PhHomeAssistantAction> actions;
  uint64_t lastListener = 0;

  // A type of event that somebody listens to.
  struct Feed {
    int listeners = 0;
    int id = 0; // of the message that asked for it, on this connection
    std::string error;
  };
  std::map<std::string, Feed> feeds;
  PhHomeAssistantEventInboxes events;
  // When each entity that stands for an event last had one.
  std::map<std::string, std::string> lastEvents;

  // Under the lock, as all below. The access token there is.
  std::optional<std::string> token() {
    const auto secret = phSecret(settings.credential);
    if (secret == fresh.token)
      fresh = {}; // it was written
    if (!fresh.token.empty() && fresh.credential == settings.credential &&
        fresh.before == secret.value_or(""))
      return fresh.token;
    return secret;
  }

  // Hands a message to the writer; its id, or 0.
  // Home Assistant wants them to rise, so they are given here, in the order in
  // which they are sent.
  int post(PhArchive message) {
    if (!connected || queue.size() >= kMostWaiting)
      return 0;
    message["id"] = ++lastId;
    queue.push_back(message.toJson());
    wake.notify_all();
    return lastId;
  }

  int postCall(const PhHomeAssistantCall &call, std::string &why) {
    if (!allowsSecurity && phHomeAssistantIsSecurity(call)) {
      why = "It is about a lock or an alarm, which the Home Assistant asset "
            "does not allow (allowSecurityActions).";
      return 0;
    }
    const auto known =
        actions.find(PhString::toLower(PhString::trim(call.action)));
    PhArchive message = phHomeAssistantCallMessage(
        call, known != actions.end() && known->second.responds, why);
    if (!why.empty())
      return 0;
    const int id = post(std::move(message));
    if (id == 0)
      why = connected ? "Too many messages wait to be sent." : kNotConnected;
    return id;
  }

  void tell(const std::string &entity) {
    const auto it = states.find(entity);
    inboxes.deliver({entity, it != states.end() ? it->second : nullptr},
                    kInboxLimit, [&](const auto &topic, const auto &) {
                      return topic.entity == entity;
                    });
  }

  void tell(const PhHomeAssistantEvent &event) {
    events.deliver(event, kInboxLimit, [](const auto &wanted, const auto &one) {
      return wanted == one.event;
    });
  }
  void ask(const std::string &event, Feed &feed) {
    feed.error.clear();
    feed.id = post(PhArchive::object(
        {{"type", "subscribe_events"}, {"event_type", event}}));
  }
  Feed *feedOf(int id) {
    const auto it = std::ranges::find_if(
        feeds, [&](const auto &feed) { return feed.second.id == id; });
    return id != 0 && it != feeds.end() ? &it->second : nullptr;
  }
  // The state of an entity that stands for an event is the time of the last
  // one. `isNews` is false for how things were as the connection was made.
  void lookForEvent(const std::string &entity, bool isNews) {
    const auto it = states.find(entity);
    if (it == states.end()) {
      lastEvents.erase(entity);
      return;
    }
    const PhHomeAssistantState &state = *it->second;
    if (!state.isAvailable())
      return; // and what it was before is known still
    const auto [last, isFirst] = lastEvents.try_emplace(entity, state.state);
    if (isFirst || std::exchange(last->second, state.state) == state.state)
      return;
    if (isNews && state.state != "unknown")
      tell(PhHomeAssistantEvent{
          entity, state.attributes.value("event_type", ""), state.attributes});
  }

  void answer(int id, PhHomeAssistantAnswer with) {
    const auto it = waiting.find(id);
    if (it == waiting.end())
      return; // nobody waits any more
    if (it->second.isForgotten) {
      if (with.is != Is::Done)
        PH_LOG_WARN("Home Assistant: {} failed: {}", it->second.action,
                    with.error);
      waiting.erase(it);
      return;
    }
    it->second.answer = std::move(with);
    answered.notify_all();
  }
};

namespace {

using Impl = PhHomeAssistantResource::Impl;

// The connection, once the token was taken: read on the device's thread,
// written to on its own.
class HomeDriver final : public PhDeviceResource::Driver {
public:
  HomeDriver(std::shared_ptr<Impl> impl, PhStatus &status,
             std::unique_ptr<PhWebSocket> socket, std::string what,
             std::function<void(const std::string &)> refuse)
      : _impl(std::move(impl)), _status(status), _socket(std::move(socket)),
        _what(std::move(what)), _refuse(std::move(refuse)) {
    {
      std::lock_guard lock(_impl->mutex);
      _quiet = _impl->quiet;
      _patience = _impl->patience;
      _impl->connected = true;
      _impl->lastId = 0;
      _impl->queue.clear();
      _impl->heardAll = false;
      const auto ask = [&](PhArchive message) {
        return _impl->post(std::move(message));
      };
      _entities = ask(PhArchive::object({{"type", "subscribe_entities"}}));
      _actions = ask(PhArchive::object({{"type", "get_services"}}));
      for (const char *event : {"service_registered", "service_removed"})
        _actionNews.insert(ask(PhArchive::object(
            {{"type", "subscribe_events"}, {"event_type", event}})));
      for (auto &[event, feed] : _impl->feeds)
        _impl->ask(event, feed);
    }
    _writer = std::jthread([this] { write(); });
  }

  ~HomeDriver() override {
    {
      std::unique_lock lock(_impl->mutex);
      _impl->connected = false;
      _impl->heardAll = false;
      for (auto &[event, feed] : _impl->feeds)
        feed.id = 0;
      _leaving = true;
      _impl->wake.notify_all();
      // What is queued still goes, unless that takes too long.
      if (!_lost)
        _lost = !_impl->wake.wait_for(lock, kGoodbye, [&] { return _written; });
      for (auto it = _impl->waiting.begin(); it != _impl->waiting.end();) {
        const int id = it++->first; // it may be gone with its answer
        if (!_impl->waiting[id].answer)
          _impl->answer(id, {Is::Failed,
                             {},
                             "The connection ended before the answer came: it "
                             "may have been done."});
      }
      _impl->queue.clear();
    }
    if (_lost)
      _socket->shutdown();
    _writer.join();
    _socket->close();
  }

  std::string describe() const override { return _what; }

  bool pump(std::chrono::milliseconds budget) override {
    const auto until = Clock::now() + budget;
    if (Clock::now() - _openedAt > kLasted)
      _impl->attempts = 0;
    PhWebSocket::Message message;
    for (;;) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
          until - Clock::now());
      if (left.count() <= 0)
        return true;
      switch (_socket->receive(message, left)) {
      case PhWebSocket::Received::Closed:
        return lose(std::format("The connection to Home Assistant is lost: {}.",
                                _socket->error()));
      case PhWebSocket::Received::Message:
        _heardAt = Clock::now();
        _pingedAt.reset();
        if (!take(PhArchive::fromJson(message.data)))
          return false;
        break;
      case PhWebSocket::Received::Nothing:
        break;
      }
      if (!look())
        return lose("Home Assistant no longer answers.");
    }
  }

private:
  bool lose(const std::string &why) {
    _lost = true;
    _status.error(why);
    return false;
  }

  // What is due by now. False when it is gone.
  bool look() {
    const auto now = Clock::now();
    if (_pingedAt)
      return now - *_pingedAt < _patience;
    std::lock_guard lock(_impl->mutex);
    if (now - _heardAt > _quiet) {
      _impl->post(PhArchive::object({{"type", "ping"}}));
      _pingedAt = now;
    }
    if (_actionsChangedAt && now - *_actionsChangedAt > kSettled) {
      _actionsChangedAt.reset();
      _actions = _impl->post(PhArchive::object({{"type", "get_services"}}));
    }
    return true;
  }

  // False when there is no going on.
  bool take(const PhArchive &message) {
    const int id = message.value("id", 0);
    const std::string type = message.value("type", "");
    if (type == "event") {
      if (id == _entities)
        takeStates(message["event"]);
      else if (_actionNews.contains(id))
        _actionsChangedAt = Clock::now();
      else
        takeEvent(id, message["event"]);
    } else if (type == "result") {
      return takeResult(id, message);
    }
    return true;
  }

  void takeStates(const PhArchive &event) {
    std::lock_guard lock(_impl->mutex);
    std::set<std::string> about;
    const bool isNews = _impl->heardAll;
    if (!isNews) {
      // The first has them all: what it does not have is gone.
      for (const auto &[id, state] : _impl->states)
        about.insert(id);
      _impl->states.clear();
      _impl->heardAll = true;
    }
    for (auto &id : phHomeAssistantApply(event, _impl->states))
      about.insert(std::move(id));
    for (const auto &id : about) {
      _impl->tell(id);
      if (phHomeAssistantIsEventEntity(id))
        _impl->lookForEvent(id, isNews);
    }
  }

  void takeEvent(int id, const PhArchive &event) {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->feedOf(id))
      return; // nobody listens any more
    const std::string type = event.value("event_type", "");
    _impl->tell(PhHomeAssistantEvent{
        type, type,
        event["data"].isObject() ? event["data"] : PhArchive::object()});
  }

  bool takeResult(int id, const PhArchive &message) {
    const PhArchive &error = message["error"];
    const std::string why = error.value("message", "");
    const bool isDone = message.value("success", false);
    if (id == _entities && !isDone) {
      _lost = true;
      _refuse(std::format("It does not tell of its entities: {}. It takes "
                          "Home Assistant 2022.4 or later.",
                          why));
      return false;
    }
    std::lock_guard lock(_impl->mutex);
    if (id == _actions) {
      if (isDone)
        _impl->actions = phHomeAssistantActions(message["result"]);
      return true;
    }
    if (Impl::Feed *feed = _impl->feedOf(id)) {
      if (!isDone)
        feed->error = error.value("code", "") == "unauthorized"
                          ? "Home Assistant tells only an administrator of "
                            "events of this type: sign in as one."
                          : "Home Assistant does not tell of it: " + why;
      return true;
    }
    if (isDone)
      _impl->answer(id, {Is::Done, message["result"]["response"], {}});
    else
      _impl->answer(id,
                    {Is::Failed,
                     {},
                     why.empty() ? error.value("code", "It failed.") : why});
    return true;
  }

  // On the writer's thread, until the driver goes: what is queued by then is
  // still sent.
  void write() {
    std::unique_lock lock(_impl->mutex);
    for (;;) {
      _impl->wake.wait(lock, [&] { return _leaving || !_impl->queue.empty(); });
      if (_impl->queue.empty())
        break;
      const std::string message = std::move(_impl->queue.front());
      _impl->queue.pop_front();
      lock.unlock();
      const bool isSent = _socket->sendText(message);
      lock.lock();
      if (!isSent)
        break; // the reader hears of it too
    }
    _written = true;
    _impl->wake.notify_all();
  }

  const std::shared_ptr<Impl> _impl;
  PhStatus &_status;
  const std::unique_ptr<PhWebSocket> _socket;
  const std::string _what;
  const std::function<void(const std::string &)> _refuse;
  std::chrono::milliseconds _quiet{};
  std::chrono::milliseconds _patience{};

  // The device's thread's. By the id of the message that asked for it.
  int _entities = 0;
  int _actions = 0;
  std::set<int> _actionNews;
  const Clock::time_point _openedAt = Clock::now();
  Clock::time_point _heardAt = Clock::now();
  std::optional<Clock::time_point> _pingedAt; // and not answered
  std::optional<Clock::time_point> _actionsChangedAt;
  bool _lost = false;

  // Under the lock.
  bool _leaving = false;
  bool _written = false; // the writer is done

  std::jthread _writer; // last: it uses the others
};

} // namespace

// ── Listening ──────────────────────────────────────────────────────────────

PhHomeAssistantListener::PhHomeAssistantListener(
    std::shared_ptr<PhHomeAssistantResource::Impl> impl,
    const std::string &entity)
    : _impl(std::move(impl)) {
  std::lock_guard lock(_impl->mutex);
  const uint64_t own = ++_impl->lastListener;
  _inbox = _impl->inboxes.open({entity, own});
  if (const auto it = _impl->states.find(entity);
      it != _impl->states.end() && _impl->heardAll)
    _impl->inboxes.deliver(
        {entity, it->second}, kInboxLimit,
        [&](const auto &topic, const auto &) { return topic.listener == own; });
}

PhHomeAssistantListener::~PhHomeAssistantListener() {
  _impl->inboxes.close(_inbox);
}

std::vector<PhHomeAssistantNews> PhHomeAssistantListener::take() {
  return _inbox->take();
}

PhHomeAssistantEventListener::PhHomeAssistantEventListener(
    std::shared_ptr<PhHomeAssistantResource::Impl> impl, std::string event)
    : _impl(std::move(impl)), _event(std::move(event)),
      _inbox(_impl->events.open(_event)) {
  if (phHomeAssistantIsEventEntity(_event))
    return; // told of with the others
  std::lock_guard lock(_impl->mutex);
  Impl::Feed &feed = _impl->feeds[_event];
  if (feed.listeners++ == 0)
    _impl->ask(_event, feed);
}

PhHomeAssistantEventListener::~PhHomeAssistantEventListener() {
  _impl->events.close(_inbox);
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->feeds.find(_event);
  if (it == _impl->feeds.end() || --it->second.listeners > 0)
    return;
  if (it->second.id != 0 && it->second.error.empty())
    _impl->post(PhArchive::object(
        {{"type", "unsubscribe_events"}, {"subscription", it->second.id}}));
  _impl->feeds.erase(it);
}

std::vector<PhHomeAssistantEvent> PhHomeAssistantEventListener::take() {
  return _inbox->take();
}

std::unique_ptr<PhHomeAssistantEventListener>
PhHomeAssistantResource::listenToEvent(const std::string &event) {
  return std::make_unique<PhHomeAssistantEventListener>(_impl, eventId(event));
}

std::string
PhHomeAssistantResource::eventError(const std::string &event) const {
  const std::string id = eventId(event);
  if (phHomeAssistantIsEventEntity(id))
    return entityError(id);
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->feeds.find(id);
  return it != _impl->feeds.end() ? it->second.error : std::string();
}

std::unique_ptr<PhHomeAssistantListener>
PhHomeAssistantResource::listen(const std::string &entity) {
  return std::make_unique<PhHomeAssistantListener>(
      _impl, PhString::toLower(PhString::trim(entity)));
}

std::string
PhHomeAssistantResource::entityError(const std::string &entity) const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->heardAll ||
      _impl->states.contains(PhString::toLower(PhString::trim(entity))))
    return {};
  return std::format("Home Assistant has no entity '{}', or its user may not "
                     "see it.",
                     entity);
}

std::shared_ptr<const PhHomeAssistantState>
PhHomeAssistantResource::find(const std::string &entity) const {
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->states.find(PhString::toLower(PhString::trim(entity)));
  return it != _impl->states.end() ? it->second : nullptr;
}

PhVariant PhHomeAssistantResource::value(const std::string &entity,
                                         const std::string &attribute) const {
  const auto state = find(entity);
  return state ? state->value(attribute).toVariant() : PhVariant();
}

// ── What there is ──────────────────────────────────────────────────────────

std::string
PhHomeAssistantResource::entityOptions(const std::string &domain) const {
  std::lock_guard lock(_impl->mutex);
  std::string all;
  std::string own;
  for (const auto &[id, state] : _impl->states) {
    const std::string line = optionLine(id, state->name());
    all += line;
    if (phHomeAssistantDomain(id) == domain)
      own += line;
  }
  return own.empty() ? all : own;
}

std::string PhHomeAssistantResource::eventOptions() const {
  std::string out;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &[id, state] : _impl->states)
      if (phHomeAssistantIsEventEntity(id))
        out += optionLine(id, state->name());
  }
  for (const auto &[type, name] : kEvents)
    out += optionLine(type, name);
  return out;
}

std::string PhHomeAssistantResource::actionOptions() const {
  std::lock_guard lock(_impl->mutex);
  std::string out;
  for (const auto &[id, action] : _impl->actions)
    out += optionLine(id, action.name);
  return out;
}

std::string
PhHomeAssistantResource::attributeOptions(const std::string &entity) const {
  std::string out;
  if (const auto state = find(entity))
    for (const auto &[name, value] : state->attributes.members())
      out += name + "\n";
  return out;
}

std::string PhHomeAssistantResource::serverVersion() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->version;
}

// ── Actions ────────────────────────────────────────────────────────────────

PhHomeAssistantAnswer
PhHomeAssistantResource::call(const PhHomeAssistantCall &call,
                              std::chrono::milliseconds timeout,
                              std::stop_token stop) {
  std::unique_lock lock(_impl->mutex);
  PhHomeAssistantAnswer answer;
  const int id = _impl->postCall(call, answer.error);
  if (id == 0) {
    // Only what is wrong with the connection may be better later.
    answer.is = _impl->connected ? Is::Failed : Is::NotSent;
    return answer;
  }
  // Nobody else takes it out: it stays where it is.
  Impl::Waiting &own = _impl->waiting[id];
  own.action = call.action;
  if (_impl->answered.wait_for(lock, stop, timeout,
                               [&] { return own.answer.has_value(); }))
    answer = std::move(*own.answer);
  else
    answer = {Is::Failed,
              {},
              stop.stop_requested()
                  ? "It was not waited for."
                  : "No answer yet: it may still be done. An action that takes "
                    "long needs a longer timeout."};
  _impl->waiting.erase(id);
  return answer;
}

bool PhHomeAssistantResource::callAction(const std::string &action,
                                         const std::string &entity,
                                         const PhVariant &data) {
  PhHomeAssistantCall call{action, phHomeAssistantEntities(entity)};
  std::string why;
  if (data.isString()) {
    const std::string text = data.toString();
    if (!PhString::trim(text).empty())
      call.data = PhArchive::fromJson(text);
  } else if (data.isValid() && !data.isNull()) {
    call.data = phValueToArchive(data);
  }
  if (!call.data.isObject())
    why = "The data is no JSON object.";
  std::lock_guard lock(_impl->mutex);
  if (const int id = why.empty() ? _impl->postCall(call, why) : 0) {
    _impl->waiting[id] = {action, true, {}};
    return true;
  }
  PH_LOG_WARN("Home Assistant: {} was not called: {}", action, why);
  return false;
}

// ── Finding one ────────────────────────────────────────────────────────────

struct PhHomeAssistantResource::Search {
  // Whom to tell on the engine's thread, by when it may be gone.
  struct Owner {
    std::mutex mutex;
    PhHomeAssistantResource *resource = nullptr;
  };
  const std::shared_ptr<Owner> owner = std::make_shared<Owner>();

  std::mutex mutex;
  std::string options;
  PhIpAddress only;
  bool isOn = false;
  Clock::time_point nextAt;
  std::jthread thread; // last: it uses the others
};

std::string PhHomeAssistantResource::urlOptions() const {
  Search &search = *_search;
  std::lock_guard lock(search.mutex);
  if (!search.isOn && Clock::now() >= search.nextAt) {
    search.isOn = true;
    search.thread =
        std::jthread([&search, only = search.only](std::stop_token stop) {
          std::string options;
          for (const PhMdnsFound &found :
               phMdnsFind("_home-assistant._tcp", kSearch, stop, only))
            if (const std::string url = phHomeAssistantUrl(found); !url.empty())
              options += optionLine(url, found.name);
          std::lock_guard lock(search.mutex);
          search.isOn = false;
          search.nextAt = Clock::now() + kSearchAgain;
          if (stop.stop_requested() || search.options == options)
            return;
          search.options = std::move(options);
          // The panel that shows the choices asks for them again.
          PhEngine::instance().post([owner = search.owner] {
            std::lock_guard lock(owner->mutex);
            if (owner->resource)
              owner->resource->notifyPropertyChanged("url");
          });
        });
  }
  return search.options;
}

void PhHomeAssistantResource::setTestNetwork(const PhIpAddress &only) {
  std::lock_guard lock(_search->mutex);
  _search->only = only;
}

// ── Signing in ─────────────────────────────────────────────────────────────

struct PhHomeAssistantResource::SignIn {
  std::mutex mutex;
  PhOAuth2Consent *consent = nullptr; // being waited for
  // What it said before, and whether it was connected then.
  PhDiagnostic before;
  bool wasStreaming = false;
  std::jthread thread; // last: it uses the others
};

std::string PhHomeAssistantResource::signIn() {
  cancelSignIn();
  Impl::Settings s;
  {
    std::lock_guard lock(_impl->mutex);
    s = _impl->settings;
  }
  const PhHomeAssistantServer server = s.server();
  std::string why;
  std::string url;
  auto consent = std::make_unique<PhOAuth2Consent>();
  if (server.address.origin.empty())
    why = "Give the URL of Home Assistant, then sign in.";
  else if (s.credential.empty())
    why = "Give the credential, a name for the secret to keep the access token "
          "in, then sign in.";
  else
    url = consent->start(server.client(), why);
  if (url.empty()) {
    statusReporter().info(why, {"signIn"});
    return PhArchive::object({{"ok", false}, {"error", why}}).toJson();
  }

  _signIn->before = status();
  _signIn->wasStreaming = isStreaming();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->isSigningIn = true;
    _impl->signInError.clear();
  }
  statusReporter().info(kSigningIn, {"cancelSignIn"});
  // Home Assistant takes a name once.
  const std::string known = std::format(
      "PhantomStudio{}, {:%F %T} UTC", name().empty() ? "" : " " + name(),
      std::chrono::floor<std::chrono::seconds>(
          std::chrono::system_clock::now()));
  _signIn->consent = consent.get();
  _signIn->thread =
      std::jthread([this, consent = std::move(consent), server, known,
                    credential = s.credential](std::stop_token stop) {
        const PhOAuth2Result signedIn = consent->wait(kSignIn);
        {
          std::lock_guard lock(_signIn->mutex);
          _signIn->consent = nullptr;
        }
        std::string error = signedIn.error;
        std::string token;
        if (signedIn.ok)
          token = phHomeAssistantLastingToken(server, signedIn.token, known,
                                              stop, error);
        finishSignIn(credential, token,
                     token.empty() && stop.stop_requested() ? "" : error);
      });
  if (auto *network = PhEngine::instance().findSubsystem<PhNetworkServer>())
    network->requestOpenUrl(
        url, std::format("Sign in to Home Assistant for '{}'", name()));
  return PhArchive::object({{"ok", true}, {"url", url}}).toJson();
}

// On the sign-in's thread. Neither a token nor an error: it was cancelled.
void PhHomeAssistantResource::finishSignIn(const std::string &credential,
                                           const std::string &token,
                                           const std::string &error) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->isSigningIn = false;
    _impl->signInError = token.empty() ? error : "";
    if (!token.empty())
      _impl->fresh = {credential, phSecret(credential).value_or(""), token};
  }
  if (!token.empty()) {
    phSetSecret(credential, token);
    PH_LOG_INFO("Home Assistant: signed in");
    statusReporter().ok("Signed in to Home Assistant.");
    reconnect();
    return;
  }
  if (!error.empty())
    PH_LOG_WARN("Home Assistant: not signed in: {}", error);
  // One that is connected goes on as it was.
  if (!error.empty() && !isStreaming())
    statusReporter().error(error, {"signIn"});
  else if (isStreaming() == _signIn->wasStreaming)
    statusReporter().report(_signIn->before);
}

void PhHomeAssistantResource::cancelSignIn() {
  _signIn->thread.request_stop();
  {
    std::lock_guard lock(_signIn->mutex);
    if (_signIn->consent)
      _signIn->consent->cancel();
  }
  if (_signIn->thread.joinable())
    _signIn->thread.join();
}

// ── The connection ─────────────────────────────────────────────────────────

PhHomeAssistantResource::PhHomeAssistantResource()
    : _impl(std::make_shared<Impl>()), _search(std::make_unique<Search>()),
      _signIn(std::make_unique<SignIn>()) {
  _search->owner->resource = this;
}

PhHomeAssistantResource::~PhHomeAssistantResource() {
  {
    std::lock_guard lock(_search->owner->mutex);
    _search->owner->resource = nullptr;
  }
  _search.reset();
  cancelSignIn();
  stopDriver();
}

std::unique_ptr<PhDeviceResource::Driver>
PhHomeAssistantResource::openDriver(std::string &why) {
  Impl::Settings s;
  std::optional<std::string> token;
  std::string signInError;
  bool isSigningIn = false;
  uint64_t reconnects = 0;
  {
    std::lock_guard lock(_impl->mutex);
    s = _impl->settings;
    reconnects = _impl->reconnects;
    token = _impl->token();
    signInError = _impl->signInError;
    isSigningIn = _impl->isSigningIn;
  }
  const auto needs = [&](const std::string &step,
                         std::vector<std::string> actions = {}) {
    statusReporter().info(step, std::move(actions));
    return nullptr;
  };
  const PhHomeAssistantServer server = s.server();
  const PhHomeAssistantAddress &address = server.address;
  if (address.socket.empty())
    return needs("Give the address Home Assistant has in a browser, such as "
                 "http://192.168.1.10:8123.");
  if (s.credential.empty())
    return needs("Give the credential, a name for the secret with the access "
                 "token. Sign In gets the token.");
  if (!token) {
    if (isSigningIn)
      return needs(kSigningIn, {"cancelSignIn"});
    why = !signInError.empty()
              ? signInError
              : phNoSecretMessage(s.credential) + ". Sign In gets it.";
    return nullptr;
  }

  auto socket = std::make_unique<PhWebSocket>();
  server.prepare(*socket);
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->inUse)
      return nullptr;
    _impl->opening = socket.get();
  }
  ++_impl->attempts;
  std::string version;
  const PhHomeAssistantLogin login =
      phHomeAssistantLogin(*socket, server, *token, version);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->opening = nullptr;
    // Stopped, or to be tried another way at once: neither is a failure.
    if (!_impl->inUse || _impl->reconnects != reconnects)
      return nullptr;
    if (!version.empty())
      _impl->version = version;
  }
  if (login == PhHomeAssistantLogin::NotConnected) {
    why = std::format("Cannot connect to {}: {}.", address.origin,
                      socket->error());
    return nullptr;
  }
  if (login == PhHomeAssistantLogin::Refused) {
    // Tried on and on, Home Assistant may ban this machine.
    refuseUntilChanged(
        std::format("Home Assistant refuses the access token: check the secret "
                    "'{}', or sign in again.",
                    s.credential),
        {"signIn", "reconnect"});
    return nullptr;
  }
  if (login != PhHomeAssistantLogin::Taken) {
    why = std::format("{} does not answer as Home Assistant.", address.origin);
    return nullptr;
  }
  return std::make_unique<HomeDriver>(
      _impl, statusReporter(), std::move(socket),
      std::format("Connected to {} (Home Assistant {}{})", address.origin,
                  version, address.isEncrypted ? "" : ", not encrypted"),
      [this](const std::string &reason) {
        refuseUntilChanged(reason, {"reconnect"});
      });
}

std::chrono::milliseconds PhHomeAssistantResource::retryInterval() const {
  return phBackoff(1s, std::max(_impl->attempts.load(), 1), kLongestRetry);
}

void PhHomeAssistantResource::reconnect() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->signInError.clear();
    ++_impl->reconnects;
    // Nor does one slow to answer hold what was changed.
    if (_impl->opening)
      _impl->opening->shutdown();
  }
  _impl->attempts = 0;
  restartDriver();
}

void PhHomeAssistantResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inUse = true;
  }
  _impl->attempts = 0;
  PhDeviceResource::onEnable();
}

void PhHomeAssistantResource::onDisable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inUse = false;
    // One slow to answer does not hold the stop.
    if (_impl->opening)
      _impl->opening->shutdown();
  }
  PhDeviceResource::onDisable();
}

void PhHomeAssistantResource::setTestPace(std::chrono::milliseconds quiet,
                                          std::chrono::milliseconds answer) {
  std::lock_guard lock(_impl->mutex);
  _impl->quiet = quiet;
  _impl->patience = answer;
}

bool PhHomeAssistantResource::allowSecurityActions() const {
  return _impl->allowsSecurity;
}
void PhHomeAssistantResource::setAllowSecurityActions(bool allow) {
  if (_impl->allowsSecurity.exchange(allow) != allow)
    notifyPropertyChanged("allowSecurityActions");
}

std::string PhHomeAssistantResource::url() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->settings.url;
}
void PhHomeAssistantResource::setUrl(const std::string &url) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.url == url)
      return;
    _impl->settings.url = url;
    // Another home's are not to be offered.
    _impl->states.clear();
    _impl->actions.clear();
    _impl->version.clear();
  }
  reconnect();
  notifyPropertyChanged("url");
}

// A setting it connects with: changing it connects again, also after a refusal.
#define PH_HOME_SETTING(Type, Arg, Get, Set, field)                            \
  Type PhHomeAssistantResource::Get() const {                                  \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhHomeAssistantResource::Set(Arg value) {                               \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    reconnect();                                                               \
    notifyPropertyChanged(#field);                                             \
  }

PH_HOME_SETTING(std::string, const std::string &, credential, setCredential,
                credential)
PH_HOME_SETTING(bool, bool, verifyCertificate, setVerifyCertificate,
                verifyCertificate)
PH_HOME_SETTING(std::string, const std::string &, caFile, setCaFile, caFile)

#undef PH_HOME_SETTING

PH_REGISTRATION {
  using R = PhHomeAssistantResource;
  PhType<R>("HomeAssistantResource")
      .module("HomeAssistant")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::AssetIcon, "home")
      .typeMeta(PhMeta::Label, "Home Assistant")
      .typeMeta(PhMeta::Description,
                "A Home Assistant, with the devices of its home, for the Home "
                "Assistant State and Home Assistant Action nodes, which share "
                "its connection.")
      .property("url", &R::url, &R::setUrl)
      .meta(PhMeta::Label, "URL")
      .meta(PhMeta::Description,
            "Where it is, as a browser has it: http://192.168.1.10:8123. Those "
            "on the same network are found by themselves.")
      .meta(PhMeta::OptionsMethod, "urlOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .property("credential", &R::credential, &R::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret with the access token. Sign In keeps it in "
            "this machine's settings (Credentials); a runtime gets it with "
            "--secret name=....")
      .property("verifyCertificate", &R::verifyCertificate,
                &R::setVerifyCertificate)
      .meta(PhMeta::Description,
            "Whether the certificate of an https address is checked. For one "
            "of its own making, give caFile rather than turn this off.")
      .property("caFile", &R::caFile, &R::setCaFile)
      .meta(PhMeta::Label, "CA File")
      .meta(PhMeta::Description,
            "A PEM file of the authority to trust instead of this machine's.")
      .meta(PhMeta::PathFilter, "Certificates (*.pem *.crt)")
      .property("allowSecurityActions", &R::allowSecurityActions,
                &R::setAllowSecurityActions)
      .meta(PhMeta::Description,
            "Whether actions on locks and alarms are sent. What a script or a "
            "scene of Home Assistant does with them is not seen from here.")
      .readOnlyProperty("serverVersion", &R::serverVersion)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The version of Home Assistant.")
      .method("callAction", &R::callAction)
      .params({"action", "entity", "data"})
      .meta(PhMeta::Description,
            "Has an action done: \"switch.turn_on\" with \"switch.fan\", or "
            "with several separated by commas. data is an object of more to "
            "say, such as {\"volume_level\": 0.4}, or null. False when it was "
            "not sent; what goes wrong later is in the log.")
      .method("value", &R::value)
      .params({"entity", "attribute"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What an entity is now, such as \"sensor.hall_temperature\": a "
            "number, true or false, or a text; or one of its attributes, when "
            "that is not empty.")
      .method("urlOptions", &R::urlOptions)
      .meta(PhMeta::ReadOnly)
      .method("signIn", &R::signIn)
      .meta(PhMeta::AssetAction, "Sign In")
      .meta(PhMeta::Description,
            "Opens Home Assistant's own page in this machine's browser to sign "
            "in, and keeps the access token that gives as the secret "
            "credential names. Says the page's address (JSON: ok, url, error).")
      .method("cancelSignIn", &R::cancelSignIn)
      .meta(PhMeta::Description, "Stops waiting for the sign-in.")
      .method("reconnect", &R::reconnect)
      .meta(PhMeta::Description,
            "Connects again now, also after a refused token.");
}
