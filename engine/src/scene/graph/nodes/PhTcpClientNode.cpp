#include "PhTcpClientNode.hpp"
#include "PhEndpoint.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhIpAddress.hpp"
#include "PhNetworkServer.hpp"
#include "PhReflection.hpp"
#include "PhTcpSocket.hpp"
#include "PhTcpStream.hpp"
#include <cstdint>
#include <mutex>
#include <string>

struct PhTcpClientNode::Impl {
  std::string address = "127.0.0.1";
  int port = 9000;
  bool sendOnChange = true;

  PhNetworkServer *injected = nullptr;
  PhTcpStream stream;

  std::mutex mutex;
  std::string received;
  bool hasReceived = false;

  std::string lastSent; // graph-thread only
  bool hasSent = false;
};

PhTcpClientNode::PhTcpClientNode() : _impl(std::make_unique<Impl>()) {
  setName("TCP Client");
  addInput("data", "string");
  addOutput("data", "string");
}

PhTcpClientNode::~PhTcpClientNode() = default;

const std::string &PhTcpClientNode::address() const { return _impl->address; }
void PhTcpClientNode::setAddress(const std::string &address) {
  if (_impl->address == address) {
    return;
  }
  _impl->address = address;
  notifyPropertyChanged("address");
}

int PhTcpClientNode::port() const { return _impl->port; }
void PhTcpClientNode::setPort(int port) {
  if (_impl->port == port) {
    return;
  }
  _impl->port = port;
  notifyPropertyChanged("port");
}

bool PhTcpClientNode::sendOnChange() const { return _impl->sendOnChange; }
void PhTcpClientNode::setSendOnChange(bool enable) {
  if (_impl->sendOnChange == enable) {
    return;
  }
  _impl->sendOnChange = enable;
  notifyPropertyChanged("sendOnChange");
}

void PhTcpClientNode::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhTcpClientNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasSent = false;
  _impl->lastSent.clear();

  PhNetworkServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().getSubsystem<PhNetworkServer>();
  if (!server) {
    return;
  }

  PhEndpoint endpoint;
  if (auto literal = PhIpAddress::fromString(_impl->address)) {
    endpoint = PhEndpoint(*literal, static_cast<uint16_t>(_impl->port));
  } else {
    auto resolved = PhIpAddress::resolve(_impl->address);
    if (resolved.empty()) {
      return;
    }
    endpoint = PhEndpoint(resolved.front(), static_cast<uint16_t>(_impl->port));
  }

  auto socket = std::make_unique<PhTcpSocket>();
  if (!socket->connect(endpoint)) {
    return; // server not reachable; no connection this run
  }
  _impl->stream.start(server, std::move(socket),
                      [this](const std::string &line) {
                        std::lock_guard<std::mutex> lock(_impl->mutex);
                        _impl->received = line;
                        _impl->hasReceived = true;
                      });
}

void PhTcpClientNode::onStop() {
  _impl->stream.stop();
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->hasReceived = false;
}

void PhTcpClientNode::process() {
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
  PhType<PhTcpClientNode>("PhTcpClientNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "address", [](const PhTcpClientNode &n) { return n.address(); },
          [](PhTcpClientNode &n, const std::string &v) { n.setAddress(v); })
      .property(
          "port", [](const PhTcpClientNode &n) { return n.port(); },
          [](PhTcpClientNode &n, int v) { n.setPort(v); })
      .property(
          "sendOnChange",
          [](const PhTcpClientNode &n) { return n.sendOnChange(); },
          [](PhTcpClientNode &n, bool v) { n.setSendOnChange(v); });
}
