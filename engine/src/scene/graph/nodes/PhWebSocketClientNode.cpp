#include "PhWebSocketClientNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhThread.hpp"
#include "PhWebSocket.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

struct PhWebSocketClientNode::Impl {
  std::string url = "ws://127.0.0.1:9001";

  PhWebSocket ws;
  PhThread thread;
  std::atomic<bool> running{false};

  std::mutex mutex;
  std::string received;
  bool hasReceived = false;

  std::string lastTrigger;
  bool hasTrigger = false;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhWebSocketClientNode::PhWebSocketClientNode()
    : _impl(std::make_unique<Impl>()) {
  setName("WebSocket Client");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("data", "string");
  addOutput("data", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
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

void PhWebSocketClientNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasTrigger = false;
  _impl->lastTrigger.clear();
  _impl->success = false;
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
  bool fire = false;
  if (!ins.empty() && ins[0]->value().isValid()) {
    const std::string trigger = ins[0]->value().toString();
    if (!_impl->hasTrigger || trigger != _impl->lastTrigger) {
      fire = _impl->hasTrigger || !trigger.empty();
      _impl->lastTrigger = trigger;
      _impl->hasTrigger = true;
    }
  }

  if (fire) {
    _impl->success = false;
    if (ins.size() > 1 && ins[1]->value().isValid()) {
      const std::string data = ins[1]->value().toString();
      if (!data.empty()) {
        _impl->success = _impl->ws.sendText(data);
      }
    }
    publishSendResult();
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

bool PhWebSocketClientNode::needsGraphTick() const { return true; }

void PhWebSocketClientNode::publishSendResult() {
  ++_impl->donePulse;
  if (!_impl->success) {
    ++_impl->failedPulse;
  }

  auto outs = getOutputs();
  if (outs.size() > 1) {
    outs[1]->setValue(PhVariant(_impl->success));
  }
  if (outs.size() > 2) {
    outs[2]->setValue(_impl->donePulse);
  }
  if (outs.size() > 3 && _impl->failedPulse > 0) {
    outs[3]->setValue(_impl->failedPulse);
  }
}

PH_REGISTRATION {
  PhType<PhWebSocketClientNode>("PhWebSocketClientNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "url", [](const PhWebSocketClientNode &n) { return n.url(); },
          [](PhWebSocketClientNode &n, const std::string &v) { n.setUrl(v); });
}
