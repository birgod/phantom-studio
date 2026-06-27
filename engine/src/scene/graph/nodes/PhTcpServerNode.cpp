#include "PhTcpServerNode.hpp"
#include "PhEndpoint.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhIpAddress.hpp"
#include "PhNetworkServer.hpp"
#include "PhReflection.hpp"
#include "PhSocketPoller.hpp"
#include "PhTcpListener.hpp"
#include "PhTcpSocket.hpp"
#include "PhTcpStream.hpp"
#include <cstdint>
#include <mutex>
#include <string>

struct PhTcpServerNode::Impl {
  int port = 9000;
  bool sendOnChange = true;

  PhNetworkServer *injected = nullptr;
  PhNetworkServer *server = nullptr;
  std::unique_ptr<PhTcpListener> listener;
  PhTcpStream stream;

  std::mutex mutex;
  std::string received;
  bool hasReceived = false;

  std::string lastSent; // graph-thread only
  bool hasSent = false;
};

PhTcpServerNode::PhTcpServerNode() : _impl(std::make_unique<Impl>()) {
  setName("TCP Server");
  addInput("data", "string");
  addOutput("data", "string");
}

PhTcpServerNode::~PhTcpServerNode() = default;

int PhTcpServerNode::port() const { return _impl->port; }
void PhTcpServerNode::setPort(int port) {
  if (_impl->port == port) {
    return;
  }
  _impl->port = port;
  notifyPropertyChanged("port");
}

bool PhTcpServerNode::sendOnChange() const { return _impl->sendOnChange; }
void PhTcpServerNode::setSendOnChange(bool enable) {
  if (_impl->sendOnChange == enable) {
    return;
  }
  _impl->sendOnChange = enable;
  notifyPropertyChanged("sendOnChange");
}

void PhTcpServerNode::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhTcpServerNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasSent = false;
  _impl->lastSent.clear();

  PhNetworkServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().getSubsystem<PhNetworkServer>();
  if (!server) {
    return;
  }

  auto listener = std::make_unique<PhTcpListener>();
  if (!listener->listen(
          PhEndpoint(PhIpAddress::any(), static_cast<uint16_t>(_impl->port)))) {
    return;
  }
  listener->setBlocking(false);
  PhSocket::Handle handle;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->server = server;
    _impl->listener = std::move(listener);
    handle = _impl->listener->handle();
  }
  server->watch(handle, PhSocketPoller::Read,
                [this](uint32_t) { onAcceptable(); });
}

void PhTcpServerNode::onAcceptable() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (!_impl->listener) {
    return;
  }
  while (auto conn = _impl->listener->accept()) {
    _impl->stream.start(_impl->server, std::move(conn),
                        [this](const std::string &line) {
                          std::lock_guard<std::mutex> lock(_impl->mutex);
                          _impl->received = line;
                          _impl->hasReceived = true;
                        });
  }
}

void PhTcpServerNode::onStop() {
  PhNetworkServer *server = nullptr;
  PhSocket::Handle handle = PhSocket::InvalidHandle;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    server = _impl->server;
    if (_impl->listener) {
      handle = _impl->listener->handle();
    }
  }
  if (server && handle != PhSocket::InvalidHandle) {
    server->unwatch(handle);
  }
  _impl->stream.stop();
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->listener.reset();
  _impl->server = nullptr;
  _impl->hasReceived = false;
}

void PhTcpServerNode::process() {
  auto ins = getInputs();
  if (!ins.empty()) {
    const auto value = ins.front()->value();
    if (value.isValid()) {
      const std::string data = value.toString();
      if (!data.empty() &&
          !(_impl->sendOnChange && _impl->hasSent && data == _impl->lastSent)) {
        if (_impl->stream.sendLine(data)) {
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
  PhType<PhTcpServerNode>("PhTcpServerNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "port", [](const PhTcpServerNode &n) { return n.port(); },
          [](PhTcpServerNode &n, int v) { n.setPort(v); })
      .property(
          "sendOnChange",
          [](const PhTcpServerNode &n) { return n.sendOnChange(); },
          [](PhTcpServerNode &n, bool v) { n.setSendOnChange(v); });
}
