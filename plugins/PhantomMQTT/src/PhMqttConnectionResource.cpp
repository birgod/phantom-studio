#include "PhMqttConnectionResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <network/PhRetry.hpp>
#include <network/PhTlsStream.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhCredentialSettings.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <unordered_set>
#include <utility>

using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;

// For each step of connecting, each answer, and the broker to take what is
// written to it.
constexpr auto kTimeout = 10s;
// A leaving client's last words.
constexpr auto kGoodbye = 1s;
constexpr auto kLongestRetry = 15s;
// A connection that lasted this long was a good one: the next try after it
// is soon again.
constexpr auto kLasted = 10s;
constexpr size_t kMostWaiting = 1000;   // messages to send
constexpr size_t kInboxLimit = 1000;    // messages to take
constexpr size_t kMostUnanswered = 100; // QoS 1, sent and not acknowledged
constexpr size_t kMostTopics = 65536;   // remembered by a listener
constexpr size_t kLargest = 16 << 20;   // a packet, in bytes

std::string madeUpClientId() {
  // 23 letters and digits are what every broker takes.
  std::random_device random;
  return std::format("phantom{:08x}{:08x}", random(), random());
}

} // namespace

// What one listener wants.
struct PhMqttFilter {
  std::string filter;
  int qos = 0;
  // On this connection.
  struct State {
    bool asked = false; // the broker, for this listener: under the lock
    // The rest only the connection's thread touches. Before the answer a
    // message may be there for an earlier listener's sake, and the retained
    // one is still to come.
    bool answered = false;
    // The topics it had a message of. Subscribing again for another listener
    // brings the retained ones again, to all: these are not news here.
    std::unordered_set<std::string> seen;
  };
  std::shared_ptr<State> state = std::make_shared<State>();
};

struct PhMqttConnectionResource::Impl {
  struct Settings {
    std::string host;
    int port = 0;
    bool tls = false;
    bool verifyCertificate = true;
    std::string caFile;
    std::string user;
    std::string credential;
    std::string clientId;
    bool keepSession = false;
    int keepAlive = 30;
    std::string willTopic;
    std::string willPayload = "offline";
    std::string onlinePayload = "online";
    bool willRetain = true;
  };
  struct Unanswered {
    uint16_t id = 0;
    PhMqttMessage message;
    bool sent = false; // on this connection
    int blamed = 0;    // for connections lost over it
  };

  const std::string ownId = madeUpClientId();
  PhMqttInboxes inboxes;
  std::atomic<int> attempts = 0; // that failed, or did not last

  mutable std::mutex mutex;
  std::condition_variable wake; // the writer
  Settings settings;
  bool inUse = false;
  PhTlsStream *opening = nullptr; // to be interrupted by a stop

  bool connected = false;
  uint64_t connections = 0; // made so far
  uint64_t reconnects = 0;  // asked for
  uint64_t reconnected = 0; // of these, what the connection was made after
  std::string ownWillTopic; // keepPresence(), while the settings have none
  std::deque<PhMqttMessage> queue;
  std::deque<Unanswered> unanswered;
  uint16_t lastId = 0;
  bool sessionKept = false; // the broker remembers what it was sent before
  // Connections lost in a row, soon and with nothing acknowledged. A broker
  // closes on a message it does not take (too large, not allowed), and with
  // QoS 1 that one would be sent again for ever: so from the second on they go
  // one by one, and the one that ends it twice is given up.
  int lostOver = 0;

  bool listenersChanged = false;
  std::map<std::string, int> subscribed;
  struct Subscribing {
    std::vector<std::string> filters;
    std::vector<std::shared_ptr<PhMqttFilter::State>> listeners;
  };
  std::map<uint16_t, Subscribing> subscribing; // not answered yet
  std::set<std::string> refused;

  // Under the lock, as all below.
  uint16_t nextId() {
    const auto taken = [&](uint16_t id) {
      return id == 0 || subscribing.contains(id) ||
             std::any_of(unanswered.begin(), unanswered.end(),
                         [&](const Unanswered &u) { return u.id == id; });
    };
    do
      ++lastId;
    while (taken(lastId));
    return lastId;
  }

  // The filters to subscribe to for all listeners. One that another covers is
  // left out: a broker may send a message once for each that takes it.
  std::map<std::string, int> wantedFilters() const {
    std::map<std::string, int> all;
    for (const auto &f : inboxes.filters())
      if (phMqttFilterError(f.filter).empty()) {
        int &qos = all[f.filter];
        qos = std::max(qos, f.qos);
      }
    std::map<std::string, int> wanted;
    for (const auto &[filter, qos] : all) {
      const auto isCovered = [&](const auto &other) {
        return other.first != filter && phMqttCovers(other.first, filter);
      };
      if (std::any_of(all.begin(), all.end(), isCovered))
        continue;
      int most = qos;
      for (const auto &[other, otherQos] : all)
        if (phMqttCovers(filter, other))
          most = std::max(most, otherQos);
      wanted[filter] = most;
    }
    return wanted;
  }

  // The packets that make the broker's subscriptions what is wanted.
  std::string subscriptionPackets() {
    const auto wanted = wantedFilters();
    const auto listeners = inboxes.filters();
    PhMqttSubscriptions add;
    for (const auto &[filter, qos] : wanted) {
      const auto has = subscribed.find(filter);
      // One that came since is to be told what is retained.
      const bool isNew = std::any_of(
          listeners.begin(), listeners.end(), [&](const PhMqttFilter &f) {
            return !f.state->asked && phMqttCovers(filter, f.filter);
          });
      if (isNew || has == subscribed.end() || has->second != qos)
        add.emplace_back(filter, qos);
    }
    std::vector<std::string> remove;
    for (const auto &[filter, qos] : subscribed)
      if (!wanted.contains(filter))
        remove.push_back(filter);
    std::string out;
    if (!add.empty()) {
      const uint16_t id = nextId();
      Subscribing &asked = subscribing[id];
      for (const auto &[filter, qos] : add) {
        asked.filters.push_back(filter);
        refused.erase(filter);
        for (const PhMqttFilter &f : listeners)
          if (phMqttCovers(filter, f.filter)) {
            f.state->asked = true;
            asked.listeners.push_back(f.state);
          }
      }
      out += phMqttSubscribe(id, add);
    }
    if (!remove.empty()) {
      for (const auto &filter : remove)
        refused.erase(filter);
      out += phMqttUnsubscribe(nextId(), remove);
    }
    subscribed = wanted;
    listenersChanged = false;
    return out;
  }

  // The next message to send, as a packet; empty when there is none, or too
  // many are unanswered.
  std::string nextMessage() {
    const bool oneByOne = lostOver >= 2;
    const auto isSent = [](const Unanswered &u) { return u.sent; };
    if (oneByOne && std::any_of(unanswered.begin(), unanswered.end(), isSent))
      return {};
    // First what the last connection did not hear was taken.
    if (const auto again =
            std::find_if_not(unanswered.begin(), unanswered.end(), isSent);
        again != unanswered.end()) {
      again->sent = true;
      return phMqttPublish(again->message, again->id, sessionKept);
    }
    if (queue.empty() ||
        (queue.front().qos > 0 && unanswered.size() >= kMostUnanswered))
      return {};
    PhMqttMessage message = std::move(queue.front());
    queue.pop_front();
    if (message.qos == 0)
      return phMqttPublish(message);
    const uint16_t id = nextId();
    std::string out = phMqttPublish(message, id);
    unanswered.push_back({id, std::move(message), true});
    return out;
  }

  // The connection was lost, `soon` after it was made. What to say of a
  // message that was given up for it, if one was.
  std::string blame(bool soon, bool acknowledged) {
    const auto sent = std::find_if(unanswered.begin(), unanswered.end(),
                                   [](const auto &u) { return u.sent; });
    if (!soon || acknowledged || sent == unanswered.end()) {
      lostOver = 0;
      return {};
    }
    if (++lostOver <= 2 || ++sent->blamed < 2)
      return {};
    const std::string said =
        std::format("The broker closes the connection over a message to '{}' "
                    "({} bytes), which was given up.",
                    sent->message.topic, sent->message.payload.size());
    unanswered.erase(sent);
    lostOver = 0;
    return said;
  }
};

namespace {

using Impl = PhMqttConnectionResource::Impl;

// A packet from the broker. Nothing when none started within `wait` (not
// `failed`), or the connection failed (`failed`, with why).
std::optional<PhMqttPacket> readPacket(PhTlsStream &stream,
                                       std::chrono::milliseconds wait,
                                       bool &failed, std::string &why) {
  failed = true;
  uint8_t first = 0;
  const long got = stream.read(&first, 1, wait);
  if (got < 0 && stream.timedOut()) {
    failed = false;
    return std::nullopt;
  }
  if (got <= 0) {
    why = got == 0 ? "The broker closed the connection." : stream.error();
    return std::nullopt;
  }
  size_t size = 0;
  uint8_t digit = 0x80;
  for (int shift = 0; digit & 0x80; shift += 7) {
    if (shift > 21) {
      why = "The broker sent something that is not MQTT.";
      return std::nullopt;
    }
    if (!stream.readExact(&digit, 1, kTimeout)) {
      why = stream.error();
      return std::nullopt;
    }
    size |= static_cast<size_t>(digit & 0x7F) << shift;
  }
  PhMqttPacket packet;
  packet.type = static_cast<PhMqttPacketType>(first >> 4);
  packet.flags = first & 0x0F;
  const bool tooLarge = size > kLargest;
  packet.body.resize(std::min(size, kLargest));
  for (size_t left = size; left > 0;) {
    // One that is too large is read all the same, over and over the same
    // bytes, for the next to be found.
    const size_t part = std::min(left, packet.body.size());
    if (!stream.readExact(packet.body.data(), part, kTimeout)) {
      why = stream.error();
      return std::nullopt;
    }
    left -= part;
  }
  failed = false;
  if (tooLarge) {
    PH_LOG_WARN("MQTT: a message of {} MB was left out: too large", size >> 20);
    return std::nullopt;
  }
  return packet;
}

// The connection, once the broker accepted it: read on the device's thread,
// written to on its own.
class MqttDriver final : public PhDeviceResource::Driver {
public:
  MqttDriver(std::shared_ptr<Impl> impl, PhStatus &status,
             std::unique_ptr<PhTlsStream> stream, std::string what,
             std::chrono::seconds keepAlive, bool sessionKept,
             std::optional<PhMqttMessage> online,
             std::optional<PhMqttMessage> offline)
      : _impl(std::move(impl)), _status(status), _stream(std::move(stream)),
        _what(std::move(what)), _keepAlive(keepAlive),
        _offline(std::move(offline)) {
    std::string first;
    {
      std::lock_guard lock(_impl->mutex);
      _impl->connected = true;
      ++_impl->connections;
      _impl->subscribed.clear();
      _impl->subscribing.clear();
      _impl->refused.clear();
      _impl->listenersChanged = true;
      for (const auto &filter : _impl->inboxes.filters())
        *filter.state = {};
      _impl->sessionKept = sessionKept;
      for (auto &u : _impl->unanswered)
        u.sent = false;
      if (online)
        first += phMqttPublish(*online);
    }
    _writer = std::jthread([this, first = std::move(first)] {
      write(first);
      std::lock_guard lock(_impl->mutex);
      _written = true;
      _impl->wake.notify_all();
    });
  }

  ~MqttDriver() override {
    {
      std::unique_lock lock(_impl->mutex);
      _impl->connected = false;
      _leaving = true;
      _impl->wake.notify_all();
      // What is queued still goes, unless the broker takes too long over it.
      if (!_lost)
        _lost = !_impl->wake.wait_for(lock, kGoodbye, [&] { return _written; });
    }
    if (_lost)
      _stream->shutdown();
    _writer.join();
    if (!_lost) {
      // Leaving in order, the broker does not send the will: it is said here.
      std::string last;
      if (_offline)
        last += phMqttPublish(*_offline);
      last += phMqttEmpty(PhMqttPacketType::Disconnect);
      _stream->write(last, kGoodbye);
    }
    _stream->close();
    std::lock_guard lock(_impl->mutex);
    // Of no use later, and nobody was told they would wait.
    std::erase_if(_impl->queue, [](const auto &m) { return m.qos == 0; });
  }

  std::string describe() const override { return _what; }

  bool pump(std::chrono::milliseconds budget) override {
    const auto until = Clock::now() + budget;
    if (Clock::now() - _openedAt > kLasted)
      _impl->attempts = 0;
    for (;;) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
          until - Clock::now());
      if (left.count() <= 0)
        return true;
      bool failed = false;
      std::string why;
      const auto packet = readPacket(*_stream, left, failed, why);
      if (failed)
        return lose(why);
      if (packet) {
        std::lock_guard lock(_impl->mutex);
        _heardAt = Clock::now();
        _pingedAt.reset();
      } else {
        std::lock_guard lock(_impl->mutex);
        if (_pingedAt && Clock::now() - *_pingedAt > kTimeout)
          why = "The broker no longer answers.";
      }
      if (!why.empty())
        return lose(why);
      if (packet && !take(*packet))
        return lose("The broker sent something that is not MQTT.");
    }
  }

private:
  bool lose(const std::string &why) {
    _lost = true;
    std::string said;
    std::string givenUp;
    {
      std::lock_guard lock(_impl->mutex);
      givenUp = _impl->blame(Clock::now() - _openedAt < kLasted, _acknowledged);
      // The writer's reason is the first one; its end of the stream ended ours.
      said = _writeError.empty() ? why : _writeError;
      if (_impl->settings.clientId != "" && Clock::now() - _openedAt < kLasted)
        said += " If another program uses the same clientId, give each its "
                "own.";
    }
    if (!givenUp.empty()) {
      PH_LOG_ERROR("MQTT: {}", givenUp);
      _impl->attempts = 1; // what was wrong is gone: soon again
    }
    _status.error(givenUp.empty() ? said : givenUp);
    return false;
  }

  bool take(const PhMqttPacket &packet) {
    switch (packet.type) {
    case PhMqttPacketType::Publish: {
      auto published = phMqttReadPublish(packet);
      if (!published)
        return false;
      deliver(std::move(published->message));
      if (published->id != 0) {
        std::lock_guard lock(_impl->mutex);
        _answers += phMqttPuback(published->id);
        _impl->wake.notify_all();
      }
      return true;
    }
    case PhMqttPacketType::Puback: {
      std::lock_guard lock(_impl->mutex);
      _acknowledged = true;
      _impl->lostOver = 0;
      std::erase_if(
          _impl->unanswered,
          [id = phMqttReadId(packet)](const auto &u) { return u.id == id; });
      _impl->wake.notify_all();
      return true;
    }
    case PhMqttPacketType::Suback:
      subscribed(packet);
      return true;
    case PhMqttPacketType::Unsuback:
    case PhMqttPacketType::Pingresp:
      return true;
    default:
      return false;
    }
  }

  void deliver(PhMqttMessage message) {
    const auto item = std::make_shared<const PhMqttMessage>(std::move(message));
    _impl->inboxes.deliver(item, kInboxLimit,
                           [&](const PhMqttFilter &f, const auto &) {
                             if (!phMqttCovers(f.filter, item->topic))
                               return false;
                             auto &seen = f.state->seen;
                             if (item->retain && seen.contains(item->topic))
                               return false;
                             if (!item->retain && !f.state->answered)
                               return true;
                             if (seen.size() >= kMostTopics)
                               seen.clear();
                             seen.insert(item->topic);
                             return true;
                           });
  }

  void subscribed(const PhMqttPacket &packet) {
    std::string refused;
    {
      std::lock_guard lock(_impl->mutex);
      const auto asked = _impl->subscribing.extract(phMqttReadId(packet));
      if (asked.empty())
        return;
      const auto &filters = asked.mapped().filters;
      for (const auto &listener : asked.mapped().listeners)
        listener->answered = true;
      for (size_t i = 0; i < filters.size() && i + 2 < packet.body.size(); ++i)
        if (static_cast<uint8_t>(packet.body[i + 2]) == 0x80) {
          _impl->refused.insert(filters[i]);
          refused += (refused.empty() ? "'" : ", '") + filters[i] + "'";
        }
    }
    if (!refused.empty())
      _status.warning(std::format(
          "{}, but the broker refuses to subscribe to {}.", _what, refused));
  }

  // On the writer's thread, until the driver goes: what is queued by then is
  // still sent.
  void write(std::string out) {
    auto wroteAt = Clock::now();
    for (;;) {
      if (!out.empty()) {
        if (!_stream->write(out, kTimeout)) {
          std::lock_guard lock(_impl->mutex);
          _writeError = std::format("The broker cannot be written to: {}.",
                                    _stream->error());
          _stream->shutdown(); // wakes the reader, which says so
          return;
        }
        out.clear();
        wroteAt = Clock::now();
      }
      std::unique_lock lock(_impl->mutex);
      const auto gather = [&] {
        out = std::exchange(_answers, {});
        if (_impl->listenersChanged && !_leaving)
          out += _impl->subscriptionPackets();
        while (out.size() < 64 * 1024) {
          const std::string message = _impl->nextMessage();
          if (message.empty())
            break;
          out += message;
        }
        return !out.empty();
      };
      // Early, for the broker not to count this as too late; and also while
      // only this end talks, to learn that the other is gone.
      const auto quietSince = std::min(wroteAt, _heardAt);
      const auto pingAt = _pingedAt ? Clock::time_point::max()
                                    : quietSince + _keepAlive * 3 / 4;
      const auto something = [&] { return gather() || _leaving; };
      if (_pingedAt)
        _impl->wake.wait_for(lock, 1s, something);
      else if (!_impl->wake.wait_until(lock, pingAt, something)) {
        out = phMqttEmpty(PhMqttPacketType::Pingreq);
        _pingedAt = Clock::now();
      }
      if (out.empty() && _leaving)
        return;
    }
  }

  const std::shared_ptr<Impl> _impl;
  PhStatus &_status;
  const std::unique_ptr<PhTlsStream> _stream;
  const std::string _what;
  const std::chrono::milliseconds _keepAlive;
  const std::optional<PhMqttMessage> _offline;
  const Clock::time_point _openedAt = Clock::now();
  bool _lost = false; // the device's thread's

  // Under the lock.
  bool _leaving = false;
  bool _written = false;      // the writer is done
  bool _acknowledged = false; // a message, on this connection
  std::string _answers;       // packets the reader has the writer send
  std::string _writeError;
  Clock::time_point _heardAt = Clock::now();
  std::optional<Clock::time_point> _pingedAt; // and not answered

  std::jthread _writer; // last: it uses the others
};

} // namespace

// ── Listening ──────────────────────────────────────────────────────────────

PhMqttListener::PhMqttListener(
    std::shared_ptr<PhMqttConnectionResource::Impl> impl,
    const std::string &filter, int qos)
    : _impl(std::move(impl)),
      _inbox(_impl->inboxes.open({filter, std::clamp(qos, 0, 1)})) {
  std::lock_guard lock(_impl->mutex);
  _impl->listenersChanged = true;
  _impl->wake.notify_all();
}

PhMqttListener::~PhMqttListener() {
  _impl->inboxes.close(_inbox);
  std::lock_guard lock(_impl->mutex);
  _impl->listenersChanged = true;
  _impl->wake.notify_all();
}

std::vector<std::shared_ptr<const PhMqttMessage>> PhMqttListener::take() {
  return _inbox->take();
}

std::unique_ptr<PhMqttListener>
PhMqttConnectionResource::listen(const std::string &filter, int qos) {
  return std::make_unique<PhMqttListener>(_impl, filter, qos);
}

std::string
PhMqttConnectionResource::filterError(const std::string &filter) const {
  if (auto why = phMqttFilterError(filter); !why.empty())
    return why;
  std::lock_guard lock(_impl->mutex);
  for (const auto &refused : _impl->refused)
    if (phMqttCovers(refused, filter))
      return std::format("The broker refuses to subscribe to '{}'.", refused);
  return {};
}

// ── Publishing ─────────────────────────────────────────────────────────────

std::string PhMqttConnectionResource::send(const PhMqttMessage &message) {
  if (auto why = phMqttTopicError(message.topic); !why.empty())
    return why;
  if (message.payload.size() > kLargest)
    return "The message is too large.";
  std::lock_guard lock(_impl->mutex);
  if (!_impl->inUse || (message.qos <= 0 && !_impl->connected))
    return "Not connected to the broker.";
  if (_impl->queue.size() >= kMostWaiting)
    return "Too many messages wait to be sent.";
  _impl->queue.push_back(message);
  _impl->queue.back().qos = std::clamp(message.qos, 0, 1);
  _impl->wake.notify_all();
  return {};
}

bool PhMqttConnectionResource::publish(const std::string &topic,
                                       const std::string &payload, int qos,
                                       bool retain) {
  const std::string why = send({topic, payload, qos, retain});
  if (!why.empty())
    PH_LOG_WARN("MQTT: '{}' was not published: {}", topic, why);
  return why.empty();
}

// ── The connection ─────────────────────────────────────────────────────────

PhMqttConnectionResource::PhMqttConnectionResource()
    : _impl(std::make_shared<Impl>()) {}

PhMqttConnectionResource::~PhMqttConnectionResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhMqttConnectionResource::openDriver(std::string &why) {
  Impl::Settings s;
  {
    std::lock_guard lock(_impl->mutex);
    s = _impl->settings;
    _impl->reconnected = _impl->reconnects;
    if (s.willTopic.empty() && !_impl->ownWillTopic.empty()) {
      const Impl::Settings usual;
      s.willTopic = _impl->ownWillTopic;
      s.willPayload = usual.willPayload;
      s.onlinePayload = usual.onlinePayload;
      s.willRetain = true;
    }
  }
  const auto needs = [&](const std::string &step) {
    statusReporter().info(step);
    return nullptr;
  };
  if (s.host.empty())
    return needs("Give the broker's host.");
  if (s.keepSession && s.clientId.empty())
    return needs("Give it a clientId: the broker keeps a session by it.");
  if (!s.willTopic.empty())
    if (const auto error = phMqttTopicError(s.willTopic); !error.empty())
      return needs("willTopic: " + error);

  PhMqttConnect hello;
  hello.clientId = s.clientId.empty() ? _impl->ownId : s.clientId;
  hello.user = s.user;
  hello.cleanSession = !s.keepSession;
  hello.keepAlive = static_cast<uint16_t>(std::clamp(s.keepAlive, 5, 3600));
  if (!s.credential.empty()) {
    if (s.user.empty())
      return needs("Give the user that logs in with the credential.");
    hello.password = phSecret(s.credential);
    if (!hello.password) {
      why = phNoSecretMessage(s.credential);
      return nullptr;
    }
  }
  std::optional<PhMqttMessage> online;
  if (!s.willTopic.empty()) {
    hello.will = PhMqttMessage{s.willTopic, s.willPayload, 1, s.willRetain};
    if (!s.onlinePayload.empty())
      online = PhMqttMessage{s.willTopic, s.onlinePayload, 0, s.willRetain};
  }
  const std::string caFile =
      s.caFile.empty() ? s.caFile : PhFilePath::resolveString(s.caFile);
  const int port = s.port > 0 ? s.port : s.tls ? 8883 : 1883;
  const std::string what =
      std::format("{}:{}{}", s.host, port, s.tls ? "" : " (not encrypted)");

  auto stream = std::make_unique<PhTlsStream>();
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->inUse)
      return nullptr;
    _impl->opening = stream.get();
  }
  ++_impl->attempts;
  std::optional<PhMqttPacket> answer;
  bool failed = false;
  const bool reached =
      stream->connect(s.host, static_cast<uint16_t>(port), kTimeout) &&
      (!s.tls ||
       stream->startClientTls({s.verifyCertificate, caFile}, kTimeout)) &&
      stream->write(phMqttConnect(hello), kTimeout);
  if (!reached)
    why = std::format("Cannot connect to {}: {}.", what, stream->error());
  else if (answer = readPacket(*stream, kTimeout, failed, why); !answer)
    why = std::format("{} does not answer as an MQTT broker{}.", what,
                      s.tls ? "" : ". It may want TLS");
  {
    std::lock_guard lock(_impl->mutex);
    _impl->opening = nullptr;
    // Stopped, or to be tried another way at once: neither is a failure.
    if (!_impl->inUse || _impl->reconnected != _impl->reconnects) {
      why.clear();
      return nullptr;
    }
  }
  if (!answer)
    return nullptr;
  if (answer->type != PhMqttPacketType::Connack || answer->body.size() < 2) {
    why = std::format("{} is not an MQTT broker.", what);
    return nullptr;
  }
  switch (answer->body[1]) {
  case 0:
    break;
  case 1:
    refuseUntilChanged("The broker does not speak MQTT 3.1.1.", {"reconnect"});
    return nullptr;
  case 2:
    refuseUntilChanged(
        std::format("The broker refuses the clientId '{}'.", hello.clientId),
        {"reconnect"});
    return nullptr;
  case 3:
    why = "The broker is not available now.";
    return nullptr;
  default:
    // Tried on and on, a broker may lock the user out.
    refuseUntilChanged(
        s.user.empty()
            ? std::string("The broker wants a login: give user and credential.")
            : std::format("The broker refuses the login of '{}': check it, and "
                          "the secret '{}'.",
                          s.user, s.credential),
        {"reconnect"});
    return nullptr;
  }
  std::optional<PhMqttMessage> offline;
  if (online)
    offline = PhMqttMessage{s.willTopic, s.willPayload, 0, s.willRetain};
  return std::make_unique<MqttDriver>(
      _impl, statusReporter(), std::move(stream), "Connected to " + what,
      std::chrono::seconds(hello.keepAlive), (answer->body[0] & 1) != 0,
      std::move(online), std::move(offline));
}

uint64_t PhMqttConnectionResource::connectionNumber() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connected ? _impl->connections : 0;
}

bool PhMqttConnectionResource::isReconnecting() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->reconnected != _impl->reconnects;
}

PhMqttConnectionResource::Presence
PhMqttConnectionResource::keepPresence(const std::string &topic) {
  {
    std::lock_guard lock(_impl->mutex);
    const Impl::Settings &s = _impl->settings;
    if (!s.willTopic.empty())
      // One that is not retained, or never says it is there, tells nothing to
      // who asks later.
      return s.willRetain && !s.onlinePayload.empty()
                 ? Presence{s.willTopic, s.onlinePayload, s.willPayload}
                 : Presence{};
    const Impl::Settings usual;
    if (!_impl->ownWillTopic.empty())
      return {_impl->ownWillTopic, usual.onlinePayload, usual.willPayload};
    _impl->ownWillTopic = topic;
  }
  reconnect();
  return keepPresence(topic);
}

std::chrono::milliseconds PhMqttConnectionResource::retryInterval() const {
  return phBackoff(1s, std::max(_impl->attempts.load(), 1), kLongestRetry);
}

void PhMqttConnectionResource::reconnect() {
  {
    std::lock_guard lock(_impl->mutex);
    ++_impl->reconnects;
    // Nor does one slow to answer hold what was changed.
    if (_impl->opening)
      _impl->opening->shutdown();
  }
  _impl->attempts = 0;
  restartDriver();
}

void PhMqttConnectionResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inUse = true;
  }
  _impl->attempts = 0;
  PhDeviceResource::onEnable();
}

void PhMqttConnectionResource::onDisable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inUse = false;
    // One slow to answer does not hold the stop.
    if (_impl->opening)
      _impl->opening->shutdown();
  }
  PhDeviceResource::onDisable();
  std::lock_guard lock(_impl->mutex);
  _impl->queue.clear();
  _impl->unanswered.clear();
}

// A setting it connects with: changing it connects again, also after a
// refusal.
#define PH_MQTT_SETTING(Type, Arg, Get, Set, field)                            \
  Type PhMqttConnectionResource::Get() const {                                 \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhMqttConnectionResource::Set(Arg value) {                              \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    reconnect();                                                               \
    notifyPropertyChanged(#field);                                             \
  }
#define PH_MQTT_TEXT(Get, Set, field)                                          \
  PH_MQTT_SETTING(std::string, const std::string &, Get, Set, field)

PH_MQTT_TEXT(host, setHost, host)
PH_MQTT_SETTING(int, int, port, setPort, port)
PH_MQTT_SETTING(bool, bool, tls, setTls, tls)
PH_MQTT_SETTING(bool, bool, verifyCertificate, setVerifyCertificate,
                verifyCertificate)
PH_MQTT_TEXT(caFile, setCaFile, caFile)
PH_MQTT_TEXT(user, setUser, user)
PH_MQTT_TEXT(credential, setCredential, credential)
PH_MQTT_TEXT(clientId, setClientId, clientId)
PH_MQTT_SETTING(bool, bool, keepSession, setKeepSession, keepSession)
PH_MQTT_SETTING(int, int, keepAlive, setKeepAlive, keepAlive)
PH_MQTT_TEXT(willTopic, setWillTopic, willTopic)
PH_MQTT_TEXT(willPayload, setWillPayload, willPayload)
PH_MQTT_TEXT(onlinePayload, setOnlinePayload, onlinePayload)
PH_MQTT_SETTING(bool, bool, willRetain, setWillRetain, willRetain)

PH_REGISTRATION {
  using R = PhMqttConnectionResource;
  PhType<R>("MqttConnectionResource")
      .module("MQTT")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::AssetIcon, "network")
      .typeMeta(PhMeta::Label, "MQTT Connection")
      .typeMeta(PhMeta::Description,
                "An MQTT broker -- Mosquitto, Home Assistant's, a cloud's -- "
                "for the MQTT Subscribe and MQTT Publish nodes, which share "
                "its connection.")
      .property("host", &R::host, &R::setHost)
      .meta(PhMeta::Description, "The broker: 192.168.1.10, mqtt.example.com.")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description, "0 is the usual one: 1883, or 8883 with TLS.")
      .property("tls", &R::tls, &R::setTls)
      .meta(PhMeta::Label, "TLS")
      .meta(PhMeta::Description,
            "Encrypts the connection. Without it the password and every "
            "message can be read on the network.")
      .property("verifyCertificate", &R::verifyCertificate,
                &R::setVerifyCertificate)
      .meta(PhMeta::EditorVisibleWhen, "tls")
      .meta(PhMeta::EditorVisibleEquals, true)
      .meta(PhMeta::Description,
            "Whether the broker's certificate is checked. For one with a "
            "certificate of its own, give caFile rather than turn this off.")
      .property("caFile", &R::caFile, &R::setCaFile)
      .meta(PhMeta::EditorVisibleWhen, "tls")
      .meta(PhMeta::EditorVisibleEquals, true)
      .meta(PhMeta::Description,
            "A PEM file of the authority to trust instead of this machine's: "
            "for a broker with a certificate of its own.")
      .meta(PhMeta::PathFilter, "Certificates (*.pem *.crt)")
      .property("user", &R::user, &R::setUser)
      .meta(PhMeta::Description, "Who it logs in as; empty for no login.")
      .property("credential", &R::credential, &R::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret with the password, which this machine's "
            "settings (Credentials) or the launch (--secret name=...) give.")
      .property("clientId", &R::clientId, &R::setClientId)
      .meta(PhMeta::Description,
            "What the broker knows this program by. Empty makes one up. Each "
            "program needs its own: a second with the same takes the first's "
            "place.")
      .property("keepSession", &R::keepSession, &R::setKeepSession)
      .meta(PhMeta::Description,
            "Has the broker keep QoS 1 messages while the connection is lost, "
            "and give them after. Needs a clientId.")
      .property("keepAlive", &R::keepAlive, &R::setKeepAlive)
      .meta(PhMeta::Min, 5)
      .meta(PhMeta::Max, 3600)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long either end may be silent before the other takes it for "
            "gone.")
      .property("willTopic", &R::willTopic, &R::setWillTopic)
      .meta(PhMeta::Description,
            "A topic that says whether this program is there: onlinePayload "
            "as it connects, willPayload once it is gone, for whatever "
            "reason. Empty for none.")
      .property("willPayload", &R::willPayload, &R::setWillPayload)
      .meta(PhMeta::Description,
            "What willTopic says once this program is gone.")
      .property("onlinePayload", &R::onlinePayload, &R::setOnlinePayload)
      .meta(PhMeta::Description,
            "What willTopic says while it is there. Empty: nothing is said "
            "then, nor when it leaves in order; only when it is lost.")
      .property("willRetain", &R::willRetain, &R::setWillRetain)
      .meta(PhMeta::Description,
            "Whether the broker keeps it for who subscribes later.")
      .method("publish", &R::publish)
      .params({"topic", "payload", "qos", "retain"})
      .meta(PhMeta::Description,
            "Publishes a message: qos 0 (at most once) or 1 (at least once), "
            "retain to have the broker keep it. False when it was not taken: "
            "the asset is not in use, or not connected with qos 0.")
      .method("reconnect", &R::reconnect)
      .meta(PhMeta::Description,
            "Connects again now, also after a refused login.");
}
