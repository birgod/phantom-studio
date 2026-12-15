#include "PhZmqNodes.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

namespace {

constexpr int64_t kRetryNs = 1'000'000'000;
// A queue a step at a time holds no more than this; the oldest go.
constexpr size_t kLongestQueue = 1024;

int64_t nanoseconds(float seconds) {
  return static_cast<int64_t>(std::max(seconds, 0.0f) * 1e9f);
}

} // namespace

// ── Common ──────────────────────────────────────────────────────────────────

PhZmqNode::PhZmqNode(const char *name, std::string endpoint, bool bind)
    : _endpoint(std::move(endpoint)), _bind(bind) {
  setName(name);
  addOutput("error", "string");
}

void PhZmqNode::setEndpoint(const std::string &endpoint) {
  if (_endpoint == endpoint)
    return;
  _endpoint = endpoint;
  reopen();
  notifyPropertyChanged("endpoint");
}

void PhZmqNode::setBind(bool bind) {
  if (_bind == bind)
    return;
  _bind = bind;
  reopen();
  notifyPropertyChanged("bind");
}

void PhZmqNode::onStart() {
  _stale = true;
  _lastTryNs = 0;
  ready();
}

void PhZmqNode::onStop() {
  _socket.close();
  _stale = true;
}

void PhZmqNode::say(const std::string &error) {
  findOutput("error")->setValue(error);
}

bool PhZmqNode::ready() {
  if (!_stale && _socket.isOpen())
    return true;
  const int64_t now = PhFrameStamp::now();
  if (_lastTryNs && now - _lastTryNs < kRetryNs)
    return false;
  _lastTryNs = now;
  std::string error;
  if (!_socket.open(pattern(), _endpoint, _bind, error) || !afterOpen(error)) {
    _socket.close();
    PH_LOG_WARN("{}: {}", getName(), error);
    say(error);
    return false;
  }
  _stale = false;
  say(std::string());
  return true;
}

// ── Send ────────────────────────────────────────────────────────────────────

PhZmqSendNode::PhZmqSendNode()
    : PhZmqNode("ZeroMQ Send", "tcp://*:5555", true) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addExecInput("send");
  addInput("topic", "string");
  addInput("data", "string");
  addOutput("success", "bool");
  addExecOutput("sent");
  addExecOutput("failed");
}

void PhZmqSendNode::setPattern(PhZmqSendPattern pattern) {
  if (_pattern == pattern)
    return;
  _pattern = pattern;
  reopen();
  notifyPropertyChanged("pattern");
}

PhZmqPattern PhZmqSendNode::pattern() const {
  return _pattern == PhZmqSendPattern::Push ? PhZmqPattern::Push
                                            : PhZmqPattern::Publish;
}

void PhZmqSendNode::process() {
  if (wiredInto("send")) {
    const uint64_t now = findInput("send")->revision();
    if (now == _seenSend)
      return;
    _seenSend = now;
  }
  if (!ready())
    return;
  std::vector<std::string> frames;
  const std::string topic = findInput("topic")->value().toString();
  if (!topic.empty())
    frames.push_back(topic);
  frames.push_back(findInput("data")->value().toString());
  std::string error;
  const bool ok = _socket.send(frames, error);
  findOutput("success")->setValue(ok);
  say(error);
  trigger(ok ? "sent" : "failed");
}

// ── Receive ─────────────────────────────────────────────────────────────────

PhZmqReceiveNode::PhZmqReceiveNode()
    : PhZmqNode("ZeroMQ Receive", "tcp://127.0.0.1:5555", false) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("data", "string");
  addOutput("topic", "string");
  addOutput("parts", "number");
  addOutput("count", "number");
  addExecOutput("received");
}

void PhZmqReceiveNode::setPattern(PhZmqReceivePattern pattern) {
  if (_pattern == pattern)
    return;
  _pattern = pattern;
  reopen();
  notifyPropertyChanged("pattern");
}

void PhZmqReceiveNode::setSubscribe(const std::string &prefix) {
  if (_subscribe == prefix)
    return;
  _subscribe = prefix;
  reopen();
  notifyPropertyChanged("subscribe");
}

void PhZmqReceiveNode::setQueue(bool queue) {
  _queue = queue;
  notifyPropertyChanged("queue");
}

PhZmqPattern PhZmqReceiveNode::pattern() const {
  return _pattern == PhZmqReceivePattern::Pull ? PhZmqPattern::Pull
                                               : PhZmqPattern::Subscribe;
}

bool PhZmqReceiveNode::afterOpen(std::string &error) {
  _waiting.clear();
  return _pattern != PhZmqReceivePattern::Subscribe ||
         _socket.subscribe(_subscribe, error);
}

void PhZmqReceiveNode::process() {
  if (!ready())
    return;
  std::vector<std::string> frames;
  std::string error;
  size_t came = 0;
  while (_socket.receive(frames, error)) {
    ++came;
    _waiting.push_back(std::move(frames));
    if (!_queue && _waiting.size() > 1)
      _waiting.erase(_waiting.begin());
  }
  if (_waiting.size() > kLongestQueue)
    _waiting.erase(_waiting.begin(),
                   _waiting.end() - static_cast<long>(kLongestQueue));
  if (!error.empty())
    say(error);
  findOutput("count")->setValue(static_cast<double>(came));
  if (_waiting.empty())
    return;
  std::vector<std::string> message = std::move(_waiting.front());
  _waiting.erase(_waiting.begin());
  findOutput("parts")->setValue(static_cast<double>(message.size()));
  findOutput("topic")->setValue(message.size() > 1 ? message.front()
                                                   : std::string());
  findOutput("data")->setValue(message.empty() ? std::string()
                                               : std::move(message.back()));
  trigger("received");
}

// ── Request ─────────────────────────────────────────────────────────────────

PhZmqRequestNode::PhZmqRequestNode()
    : PhZmqNode("ZeroMQ Request", "tcp://127.0.0.1:5556", false) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("send");
  addInput("data", "string");
  addOutput("reply", "string");
  addOutput("busy", "bool");
  addExecOutput("replied");
  addExecOutput("failed");
}

void PhZmqRequestNode::setTimeout(float seconds) {
  _timeout = std::max(seconds, 0.01f);
  notifyPropertyChanged("timeout");
}

void PhZmqRequestNode::onStart() {
  PhZmqNode::onStart();
  _seenSend = findInput("send")->revision();
  _waiting = false;
}

void PhZmqRequestNode::process() {
  if (!ready())
    return;
  const int64_t now = PhFrameStamp::now();
  const uint64_t send = findInput("send")->revision();
  if (send != _seenSend) {
    _seenSend = send;
    std::string error;
    if (_socket.send({findInput("data")->value().toString()}, error)) {
      _waiting = true;
      _sentNs = now;
    } else {
      say(error);
      trigger("failed");
    }
  }
  if (_waiting) {
    std::vector<std::string> frames;
    std::string error;
    if (_socket.receive(frames, error)) {
      _waiting = false;
      say(std::string());
      findOutput("reply")->setValue(frames.empty() ? std::string()
                                                   : std::move(frames.back()));
      trigger("replied");
    } else if (!error.empty() || now - _sentNs > nanoseconds(_timeout)) {
      _waiting = false;
      say(!error.empty() ? error : std::string("No reply in time"));
      trigger("failed");
    }
  }
  findOutput("busy")->setValue(_waiting);
}

// ── Reply ───────────────────────────────────────────────────────────────────

PhZmqReplyNode::PhZmqReplyNode()
    : PhZmqNode("ZeroMQ Reply", "tcp://*:5556", true) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("respond");
  addInput("reply", "string");
  addOutput("request", "string");
  addOutput("waiting", "bool");
  addExecOutput("received");
}

void PhZmqReplyNode::setTimeout(float seconds) {
  _timeout = std::max(seconds, 0.01f);
  notifyPropertyChanged("timeout");
}

void PhZmqReplyNode::onStart() {
  PhZmqNode::onStart();
  _seenRespond = findInput("respond")->revision();
  _asked = false;
}

void PhZmqReplyNode::answer() {
  std::string error;
  if (!_socket.send({findInput("reply")->value().toString()}, error))
    say(error);
  _asked = false;
}

void PhZmqReplyNode::process() {
  if (!ready())
    return;
  const int64_t now = PhFrameStamp::now();
  const uint64_t respond = findInput("respond")->revision();
  const bool fired = respond != _seenRespond;
  _seenRespond = respond;
  if (_asked && (fired || now - _askedNs > nanoseconds(_timeout)))
    answer();
  if (!_asked) {
    std::vector<std::string> frames;
    std::string error;
    if (_socket.receive(frames, error)) {
      _asked = true;
      _askedNs = now;
      findOutput("request")->setValue(
          frames.empty() ? std::string() : std::move(frames.back()));
      trigger("received");
      // Nothing to say when: what is on `reply` now.
      if (!wiredInto("respond"))
        answer();
    } else if (!error.empty()) {
      say(error);
    }
  }
  findOutput("waiting")->setValue(_asked);
}

PH_REGISTRATION {
  PhEnum<PhZmqSendPattern>("ZmqSendPattern")
      .module("ZeroMQ")
      .value("Publish", PhZmqSendPattern::Publish)
      .value("Push", PhZmqSendPattern::Push);
  PhEnum<PhZmqReceivePattern>("ZmqReceivePattern")
      .module("ZeroMQ")
      .value("Subscribe", PhZmqReceivePattern::Subscribe)
      .value("Pull", PhZmqReceivePattern::Pull);

  const char *endpoint =
      "Where: tcp://*:5555 to bind every interface, tcp://host:5555 to "
      "connect, ipc://name, inproc://name (within this program).";
  const char *bind =
      "Bind the endpoint (wait for others to connect) rather than connect to "
      "it. One side of a pair binds, the other connects.";

  PhType<PhZmqNode>("ZmqNode")
      .module("ZeroMQ")
      .base_class<PhGraphNode>()
      .property(
          "endpoint", [](const PhZmqNode &n) { return n.getEndpoint(); },
          [](PhZmqNode &n, const std::string &v) { n.setEndpoint(v); })
      .meta(PhMeta::Description, endpoint)
      .property("bind", &PhZmqNode::getBind, &PhZmqNode::setBind)
      .meta(PhMeta::Description, bind);

  PhType<PhZmqSendNode>("ZmqSendNode")
      .module("ZeroMQ")
      .constructor<>()
      .base_class<PhZmqNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("ZeroMQ Send"))
      .property("pattern", &PhZmqSendNode::getPattern,
                &PhZmqSendNode::setPattern)
      .meta(PhMeta::Description,
            "Publish: to every subscriber, with a topic as the first frame. "
            "Push: to one puller after another.");

  PhType<PhZmqReceiveNode>("ZmqReceiveNode")
      .module("ZeroMQ")
      .constructor<>()
      .base_class<PhZmqNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta("label", std::string("ZeroMQ Receive"))
      .property("pattern", &PhZmqReceiveNode::getPattern,
                &PhZmqReceiveNode::setPattern)
      .meta(PhMeta::Description,
            "Subscribe: from a publisher. Pull: from a pusher.")
      .property(
          "subscribe",
          [](const PhZmqReceiveNode &n) { return n.getSubscribe(); },
          [](PhZmqReceiveNode &n, const std::string &v) { n.setSubscribe(v); })
      .meta(PhMeta::Description,
            "Subscribe to topics beginning with this; empty for all of them.")
      .property("queue", &PhZmqReceiveNode::getQueue,
                &PhZmqReceiveNode::setQueue)
      .meta(PhMeta::Description,
            "One message a step, every one in order, rather than the latest.");

  PhType<PhZmqRequestNode>("ZmqRequestNode")
      .module("ZeroMQ")
      .constructor<>()
      .base_class<PhZmqNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("ZeroMQ Request"))
      .property("timeout", &PhZmqRequestNode::getTimeout,
                &PhZmqRequestNode::setTimeout)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Description, "Seconds to wait for the reply.");

  PhType<PhZmqReplyNode>("ZmqReplyNode")
      .module("ZeroMQ")
      .constructor<>()
      .base_class<PhZmqNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("ZeroMQ Reply"))
      .property("timeout", &PhZmqReplyNode::getTimeout,
                &PhZmqReplyNode::setTimeout)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Description,
            "Seconds a request waits for `respond` before `reply` goes back as "
            "it is.");
}
