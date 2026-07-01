#include "PhWebSocketServerNode.hpp"
#include "PhEndpoint.hpp"
#include "PhGraphPort.hpp"
#include "PhIpAddress.hpp"
#include "PhReflection.hpp"
#include "PhTcpListener.hpp"
#include "PhTcpSocket.hpp"
#include "PhThread.hpp"
#include "PhWebSocket.hpp"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

struct PhWebSocketServerNode::Impl {
  int port = 9001;

  PhTcpListener listener;
  uint16_t boundPort = 0;
  PhThread thread;
  std::atomic<bool> running{false};

  std::mutex mutex;
  std::shared_ptr<PhWebSocket> connection; // current client
  std::string received;
  bool hasReceived = false;

  std::string lastTrigger;
  bool hasTrigger = false;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  void serverLoop() {
    while (running.load()) {
      auto conn = listener.accept(); // blocking
      if (!running.load()) {
        break; // woken by the shutdown self-connect
      }
      if (!conn) {
        continue;
      }
      auto ws = std::make_shared<PhWebSocket>();
      if (!ws->accept(std::move(conn))) {
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(mutex);
        connection = ws;
      }
      PhWebSocket::Message msg;
      while (running.load() && ws->receive(msg)) {
        std::lock_guard<std::mutex> lock(mutex);
        received = msg.data;
        hasReceived = true;
      }
      {
        std::lock_guard<std::mutex> lock(mutex);
        if (connection == ws) {
          connection.reset();
        }
      }
    }
  }
};

PhWebSocketServerNode::PhWebSocketServerNode()
    : _impl(std::make_unique<Impl>()) {
  setName("WebSocket Server");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("data", "string");
  addOutput("data", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhWebSocketServerNode::~PhWebSocketServerNode() = default;

int PhWebSocketServerNode::port() const { return _impl->port; }
void PhWebSocketServerNode::setPort(int port) {
  if (_impl->port == port) {
    return;
  }
  _impl->port = port;
  notifyPropertyChanged("port");
}

void PhWebSocketServerNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasTrigger = false;
  _impl->lastTrigger.clear();
  _impl->success = false;

  if (!_impl->listener.listen(
          PhEndpoint(PhIpAddress::any(), static_cast<uint16_t>(_impl->port)))) {
    return;
  }
  _impl->boundPort = _impl->listener.localEndpoint().port();
  _impl->running = true;
  _impl->thread.start([this] { _impl->serverLoop(); });
}

void PhWebSocketServerNode::onStop() {
  _impl->running = false;

  // Interrupt a blocked receive on the current connection.
  std::shared_ptr<PhWebSocket> current;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    current = _impl->connection;
  }
  if (current) {
    current->shutdown();
  }

  // Wake a blocked accept() by self-connecting to the listener.
  if (_impl->boundPort != 0) {
    PhTcpSocket waker;
    waker.connect(PhEndpoint(PhIpAddress::loopback(), _impl->boundPort));
  }

  if (_impl->thread.joinable()) {
    _impl->thread.join();
  }
  _impl->listener.close();
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->connection.reset();
}

void PhWebSocketServerNode::process() {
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
        std::shared_ptr<PhWebSocket> current;
        {
          std::lock_guard<std::mutex> lock(_impl->mutex);
          current = _impl->connection;
        }
        _impl->success = current && current->sendText(data);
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

bool PhWebSocketServerNode::needsGraphTick() const { return true; }

void PhWebSocketServerNode::publishSendResult() {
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
  PhType<PhWebSocketServerNode>("PhWebSocketServerNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "port", [](const PhWebSocketServerNode &n) { return n.port(); },
          [](PhWebSocketServerNode &n, int v) { n.setPort(v); });
}
