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
  bool sendOnChange = true;

  PhTcpListener listener;
  uint16_t boundPort = 0;
  PhThread thread;
  std::atomic<bool> running{false};

  std::mutex mutex;
  std::shared_ptr<PhWebSocket> connection; // current client
  std::string received;
  bool hasReceived = false;

  std::string lastSent; // graph-thread only
  bool hasSent = false;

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
  addInput("data", "string");
  addOutput("data", "string");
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

bool PhWebSocketServerNode::sendOnChange() const { return _impl->sendOnChange; }
void PhWebSocketServerNode::setSendOnChange(bool enable) {
  if (_impl->sendOnChange == enable) {
    return;
  }
  _impl->sendOnChange = enable;
  notifyPropertyChanged("sendOnChange");
}

void PhWebSocketServerNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasSent = false;
  _impl->lastSent.clear();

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
  if (!ins.empty()) {
    const auto value = ins.front()->value();
    if (value.isValid()) {
      const std::string data = value.toString();
      if (!data.empty() &&
          !(_impl->sendOnChange && _impl->hasSent && data == _impl->lastSent)) {
        std::shared_ptr<PhWebSocket> current;
        {
          std::lock_guard<std::mutex> lock(_impl->mutex);
          current = _impl->connection;
        }
        if (current && current->sendText(data)) {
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
  PhType<PhWebSocketServerNode>("PhWebSocketServerNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "port", [](const PhWebSocketServerNode &n) { return n.port(); },
          [](PhWebSocketServerNode &n, int v) { n.setPort(v); })
      .property(
          "sendOnChange",
          [](const PhWebSocketServerNode &n) { return n.sendOnChange(); },
          [](PhWebSocketServerNode &n, bool v) { n.setSendOnChange(v); });
}
