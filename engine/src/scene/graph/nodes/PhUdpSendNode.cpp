#include "PhUdpSendNode.hpp"
#include "PhEndpoint.hpp"
#include "PhGraphPort.hpp"
#include "PhIpAddress.hpp"
#include "PhReflection.hpp"
#include "PhUdpSocket.hpp"
#include <cstdint>
#include <string>

struct PhUdpSendNode::Impl {
  std::string address = "127.0.0.1";
  int port = 9000;
  bool sendOnChange = true;

  PhUdpSocket socket;
  PhEndpoint target;
  bool ready = false;
  std::string lastSent;
  bool hasSent = false;
};

PhUdpSendNode::PhUdpSendNode() : _impl(std::make_unique<Impl>()) {
  setName("UDP Send");
  addInput("data", "string");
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

bool PhUdpSendNode::sendOnChange() const { return _impl->sendOnChange; }
void PhUdpSendNode::setSendOnChange(bool enable) {
  if (_impl->sendOnChange == enable) {
    return;
  }
  _impl->sendOnChange = enable;
  notifyPropertyChanged("sendOnChange");
}

void PhUdpSendNode::onStart() {
  _impl->ready = false;
  _impl->hasSent = false;
  _impl->lastSent.clear();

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
  if (!_impl->ready) {
    return;
  }
  auto ins = getInputs();
  if (ins.empty()) {
    return;
  }
  const auto value = ins.front()->value();
  if (!value.isValid()) {
    return;
  }
  const std::string data = value.toString();
  if (data.empty()) {
    return; // nothing to send yet / empty payload
  }
  if (_impl->sendOnChange && _impl->hasSent && data == _impl->lastSent) {
    return; // unchanged since the last send
  }
  _impl->socket.sendTo(data.data(), data.size(), _impl->target);
  _impl->lastSent = data;
  _impl->hasSent = true;
}

PH_REGISTRATION {
  PhType<PhUdpSendNode>("PhUdpSendNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Network")
      .property(
          "address", [](const PhUdpSendNode &n) { return n.address(); },
          [](PhUdpSendNode &n, const std::string &v) { n.setAddress(v); })
      .property(
          "port", [](const PhUdpSendNode &n) { return n.port(); },
          [](PhUdpSendNode &n, int v) { n.setPort(v); })
      .property(
          "sendOnChange",
          [](const PhUdpSendNode &n) { return n.sendOnChange(); },
          [](PhUdpSendNode &n, bool v) { n.setSendOnChange(v); });
}
