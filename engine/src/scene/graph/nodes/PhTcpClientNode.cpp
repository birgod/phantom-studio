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

  PhNetworkServer *injected = nullptr;
  PhTcpStream stream;

  std::mutex mutex;
  std::string received;
  bool hasReceived = false;

  std::string lastTrigger;
  bool hasTrigger = false;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhTcpClientNode::PhTcpClientNode() : _impl(std::make_unique<Impl>()) {
  setName("TCP Client");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("data", "string");
  addOutput("data", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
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

void PhTcpClientNode::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhTcpClientNode::onStart() {
  _impl->hasReceived = false;
  _impl->hasTrigger = false;
  _impl->lastTrigger.clear();
  _impl->success = false;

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
      if (!data.empty())
        _impl->success = _impl->stream.sendLine(data);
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

bool PhTcpClientNode::needsGraphTick() const { return true; }

void PhTcpClientNode::publishSendResult() {
  ++_impl->donePulse;
  if (!_impl->success)
    ++_impl->failedPulse;

  auto outs = getOutputs();
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->success));
  if (outs.size() > 2)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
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
          [](PhTcpClientNode &n, int v) { n.setPort(v); });
}
