#include "PhAxisEvents.hpp"

#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <network/PhWebSocket.hpp>
#include <serialization/PhArchive.hpp>
#include "PhAxisClient.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

namespace {

// Waiting events past this are dropped, oldest first: a graph that stopped
// taking them must not grow without end.
constexpr size_t kMostWaiting = 1024;
// After a drop, and after a refusal no retry fixes (a filter the camera does
// not take, a password refused) -- tried every second, a camera would lock
// the account.
constexpr auto kRetry = std::chrono::seconds(2);
constexpr auto kRetryRefused = std::chrono::seconds(30);

PhAxisEventItems itemsOf(const PhArchive &object) {
  PhAxisEventItems items;
  if (!object.isObject())
    return items;
  for (const auto &[name, value] : object.members())
    items.emplace_back(name, value.isString() ? value.asString()
                                              : value.toJson());
  return items;
}

} // namespace

std::string PhAxisEvent::identity() const {
  std::string id = topic;
  for (const auto &[name, value] : source)
    id += "\n" + name + "=" + value;
  return id;
}

std::optional<PhAxisEvent> phAxisParseNotification(std::string_view message) {
  const PhArchive json = PhArchive::fromJson(message);
  if (json.value("method", "") != "events:notify")
    return std::nullopt;
  const PhArchive &n = json["params"]["notification"];
  if (!n.isObject())
    return std::nullopt;
  PhAxisEvent event;
  event.topic = n.value("topic", "");
  event.timestamp = n.value("timestamp", int64_t{0});
  const PhArchive &m = n["message"];
  event.source = itemsOf(m["source"]);
  event.key = itemsOf(m["key"]);
  event.data = itemsOf(m["data"]);
  return event;
}

std::optional<std::string> phAxisConfigureAnswer(std::string_view message) {
  const PhArchive json = PhArchive::fromJson(message);
  if (json.value("method", "") != "events:configure")
    return std::nullopt;
  if (const PhArchive &error = json["error"]; error.isObject())
    return std::format("{} ({})", error.value("message", "refused"),
                       error.value("code", int64_t{0}));
  return std::string();
}

std::string phAxisTopicExpression(const std::string &topics) {
  std::string expression;
  std::string part;
  const auto flush = [&] {
    const auto trimmed = PhString::trim(part);
    if (!trimmed.empty()) {
      if (!expression.empty())
        expression += '|';
      expression += trimmed;
    }
    part.clear();
  };
  for (const char c : topics) {
    if (c == '\n' || c == '\r' || c == '|' || c == ',')
      flush();
    else
      part += c;
  }
  flush();
  return expression;
}

std::string phAxisConfigureRequest(const std::string &expression) {
  return PhArchive::object(
             {{"apiVersion", "1.0"},
              {"context", "phantom"},
              {"method", "events:configure"},
              {"params",
               PhArchive::object(
                   {{"eventFilterList",
                     PhArchive::array({PhArchive::object(
                         {{"topicFilter", expression}})})}})}})
      .toJson();
}

struct PhAxisEventStream::Impl {
  Target target;
  std::jthread thread;

  mutable std::mutex mutex;
  std::condition_variable_any wake;
  std::deque<PhAxisEvent> waiting;
  bool connected = false;
  std::string problem;
  // The socket open now, so stop() can interrupt a receive.
  PhWebSocket *socket = nullptr;

  void say(const std::string &why) {
    std::lock_guard lock(mutex);
    connected = false;
    problem = why;
  }

  void add(PhAxisEvent event) {
    std::lock_guard lock(mutex);
    const std::string id = event.identity();
    for (PhAxisEvent &w : waiting)
      if (w.identity() == id) {
        w = std::move(event);
        return;
      }
    waiting.push_back(std::move(event));
    while (waiting.size() > kMostWaiting)
      waiting.pop_front();
  }

  bool rest(std::stop_token stop, std::chrono::seconds seconds) {
    std::unique_lock lock(mutex);
    wake.wait_for(lock, stop, seconds, [] { return false; });
    return !stop.stop_requested();
  }

  // One subscription, until it drops or is stopped. Whether what ended it is
  // one no quick retry fixes.
  bool subscribe(std::stop_token stop, const Target &t,
                 const std::string &expression) {
    PhAxisClient client(t.host, t.port, t.user, t.password);
    // Short: stopping waits for a request under way.
    client.setTimeouts(2, 3);
    const std::string token = client.webSocketSession();
    if (token.empty()) {
      if (!client.problem().empty()) {
        say(client.problem());
        return true;
      }
      say("The camera at " + t.host + " does not answer.");
      return false;
    }

    PhWebSocket ws;
    {
      std::lock_guard lock(mutex);
      if (stop.stop_requested())
        return false;
      socket = &ws;
    }
    const auto forget = [&] {
      std::lock_guard lock(mutex);
      socket = nullptr;
    };
    const int wsPort = t.wsPort > 0 ? t.wsPort : t.port;
    const std::string url = std::format(
        "ws://{}:{}/vapix/ws-data-stream?wssession={}&sources=events", t.host,
        wsPort, token);
    if (!ws.connect(url) || !ws.sendText(phAxisConfigureRequest(expression))) {
      forget();
      if (!stop.stop_requested())
        say("The camera's event WebSocket does not open: " + ws.error());
      return false;
    }
    {
      // Asked to stop while connecting: stop() found nothing to interrupt
      // yet. After this, it does.
      std::lock_guard lock(mutex);
      if (stop.stop_requested()) {
        socket = nullptr;
        return false;
      }
    }

    bool refused = false;
    PhWebSocket::Message message;
    while (!stop.stop_requested() && ws.receive(message)) {
      if (message.binary)
        continue;
      if (auto event = phAxisParseNotification(message.data)) {
        add(std::move(*event));
      } else if (auto answer = phAxisConfigureAnswer(message.data)) {
        if (!answer->empty()) {
          say("The camera refused the topics \"" + expression + "\": " +
              *answer);
          refused = true;
          break;
        }
        std::lock_guard lock(mutex);
        connected = true;
        problem.clear();
      }
    }
    const std::string why = ws.error();
    forget();
    ws.close();
    if (!refused && !stop.stop_requested())
      say("The camera's event WebSocket closed" +
          (why.empty() ? std::string(".") : ": " + why));
    return refused;
  }

  void run(std::stop_token stop, Target t) {
    const std::string expression = phAxisTopicExpression(t.topics);
    std::string logged;
    while (!stop.stop_requested()) {
      if (t.host.empty()) {
        say("Choose the camera.");
        return;
      }
      if (expression.empty()) {
        say("Name the topics to receive (\"tns1:VideoSource//.\").");
        return;
      }
      const bool refused = subscribe(stop, t, expression);
      if (stop.stop_requested())
        return;
      {
        std::lock_guard lock(mutex);
        if (problem != logged && !problem.empty())
          PH_LOG_WARN("AXIS events from {}: {}", t.host, problem);
        logged = problem;
      }
      if (!rest(stop, refused ? kRetryRefused : kRetry))
        return;
    }
  }
};

PhAxisEventStream::PhAxisEventStream() : _impl(std::make_unique<Impl>()) {}

PhAxisEventStream::~PhAxisEventStream() { stop(); }

void PhAxisEventStream::start(Target target) {
  stop();
  _impl->target = target;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->waiting.clear();
    _impl->problem.clear();
    _impl->connected = false;
  }
  _impl->thread = std::jthread(
      [impl = _impl.get(), target = std::move(target)](std::stop_token stop) {
        impl->run(stop, target);
      });
}

void PhAxisEventStream::stop() {
  if (!_impl->thread.joinable())
    return;
  _impl->thread.request_stop();
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->socket)
      _impl->socket->shutdown(); // out of a receive
  }
  _impl->thread.join();
  _impl->thread = {};
  std::lock_guard lock(_impl->mutex);
  _impl->connected = false;
}

bool PhAxisEventStream::running() const { return _impl->thread.joinable(); }

const PhAxisEventStream::Target &PhAxisEventStream::target() const {
  return _impl->target;
}

std::optional<PhAxisEvent> PhAxisEventStream::next() {
  std::lock_guard lock(_impl->mutex);
  if (_impl->waiting.empty())
    return std::nullopt;
  PhAxisEvent event = std::move(_impl->waiting.front());
  _impl->waiting.pop_front();
  return event;
}

bool PhAxisEventStream::connected() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connected;
}

std::string PhAxisEventStream::problem() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->problem;
}
