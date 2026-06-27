#include "PhWebSocketClientNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhThread.hpp"
#include "PhWebSocket.hpp"
#include <atomic>
#include <mutex>
#include <string>

struct PhWebSocketClientNode::Impl {
  std::string url = "ws://127.0.0.1:9001";
  bool sendOnChange = true;

  PhWebSocket ws;
  PhThread thread;
  std::atomic<bool> running{false};

  std::mutex mutex;
  std::string received;
  bool hasReceived = false;

  std::string lastSent; // graph-thread only
  bool hasSent = false;
};

PhWebSocketClientNode::PhWebSocketClientNode()
    : _impl(std::make_unique<Impl>()) {
  setName("WebSocket Client");
  addInput("data", "string");
  addOutput("data", "string");
}

PhWebSocketClientNode::~PhWebSocketClientNode() = default;

const std::string &PhWebSocketClientNode::url() const { return _impl->url; }
void PhWebSocketClientNode::setUrl(const std::string &url) {
  if (_impl->url == url) {
    return;
  }
  _impl->url = url;
  notifyPropertyChanged("url");
}

bool PhWebSocketClientNode::sendOnChange() const { return _impl->sendOnChange; }
void PhWebSocketClientNode::setSendOnChange(bool enable) {
  if (_impl->sendOnChange == enable) {
    return;
  }
  _impl->sendOnChange = enable;
  notifyPropertyChanged("sendOnChange");
}

void PhWebSocketClientNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasSent = false;
  _impl->lastSent.clear();
  _impl->running = true;

  const std::string url = _impl->url;
  _impl->thread.start([this, url] {
    if (!_impl->ws.connect(url)) {
      _impl->running = false;
      return;
    }
    PhWebSocket::Message msg;
    while (_impl->running.load() && _impl->ws.receive(msg)) {
      std::lock_guard<std::mutex> lock(_impl->mutex);
      _impl->received = msg.data;
      _impl->hasReceived = true;
    }
  });
}

void PhWebSocketClientNode::onStop() {
  _impl->running = false;
  _impl->ws.shutdown(); // interrupt the blocking receive
  if (_impl->thread.joinable()) {
    _impl->thread.join();
  }
  _impl->ws.close();
}

void PhWebSocketClientNode::process() {
  auto ins = getInputs();
  if (!ins.empty()) {
    const auto value = ins.front()->value();
    if (value.isValid()) {
      const std::string data = value.toString();
      if (!data.empty() &&
          !(_impl->sendOnChange && _impl->hasSent && data == _impl->lastSent)) {
        if (_impl->ws.sendText(data)) {
          _impl->lastSent = data;
          _impl->hasSent = true;
        }
      }
    }
  }

  std::string received;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    received = _impl->received;
  }
  auto outs = getOutputs();
  if (!outs.empty()) {
    outs.front()->setValue(PhVariant(received));
  }
}

PH_REGISTRATION {
  PhType<PhWebSocketClientNode>("PhWebSocketClientNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "url", [](const PhWebSocketClientNode &n) { return n.url(); },
          [](PhWebSocketClientNode &n, const std::string &v) { n.setUrl(v); })
      .property(
          "sendOnChange",
          [](const PhWebSocketClientNode &n) { return n.sendOnChange(); },
          [](PhWebSocketClientNode &n, bool v) { n.setSendOnChange(v); });
}
