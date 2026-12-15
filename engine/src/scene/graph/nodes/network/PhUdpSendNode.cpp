#include "scene/graph/nodes/network/PhUdpSendNode.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
#include <string>

struct PhUdpSendNode::Impl {
  std::string address = "127.0.0.1";
  int port = 9000;

  PhUdpSocket socket;
  PhEndpoint target;
  bool ready = false;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhUdpSendNode::PhUdpSendNode() : _impl(std::make_unique<Impl>()) {
  setName("UDP Send");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("data", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhUdpSendNode::~PhUdpSendNode() = default;

const std::string &PhUdpSendNode::address() const { return _impl->address; }
void PhUdpSendNode::setAddress(const std::string &address) {
  if (_impl->address == address) {
    return;
  }
  _impl->address = address;
  notifyPropertyChanged("address");
}

int PhUdpSendNode::port() const { return _impl->port; }
void PhUdpSendNode::setPort(int port) {
  if (_impl->port == port) {
    return;
  }
  _impl->port = port;
  notifyPropertyChanged("port");
}

void PhUdpSendNode::onStart() {
  _impl->ready = false;
  _impl->success = false;

  PhIpAddress addr;
  if (auto literal = PhIpAddress::fromString(_impl->address)) {
    addr = *literal;
  } else {
    auto resolved = PhIpAddress::resolve(_impl->address);
    if (resolved.empty()) {
      return;
    }
    addr = resolved.front();
  }
  _impl->target = PhEndpoint(addr, static_cast<uint16_t>(_impl->port));
  if (!_impl->socket.open(addr.family())) {
    return;
  }
  _impl->ready = true;
}

void PhUdpSendNode::onStop() {
  _impl->socket.close();
  _impl->ready = false;
}

void PhUdpSendNode::process() {
  _impl->success = false;
  if (!_impl->ready) {
    publishResult();
    return;
  }
  auto ins = getInputs();
  if (ins.size() < 2) {
    publishResult();
    return;
  }
  const auto value = ins[1]->value();
  if (!value.isValid()) {
    publishResult();
    return;
  }
  const std::string data = value.toString();
  if (data.empty()) {
    publishResult();
    return;
  }
  _impl->success =
      _impl->socket.sendTo(data.data(), data.size(), _impl->target) ==
      static_cast<long>(data.size());
  publishResult();
}

void PhUdpSendNode::publishResult() {
  if (!_impl->success)
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(_impl->success));
  if (outs.size() > 1 && _impl->donePulse > 0)
    outs[1]->setValue(_impl->donePulse);
  if (outs.size() > 2 && _impl->failedPulse > 0)
    outs[2]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhUdpSendNode>("UdpSendNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .property(
          "address", [](const PhUdpSendNode &n) { return n.address(); },
          [](PhUdpSendNode &n, const std::string &v) { n.setAddress(v); })
      .property(
          "port", [](const PhUdpSendNode &n) { return n.port(); },
          [](PhUdpSendNode &n, int v) { n.setPort(v); });
}
