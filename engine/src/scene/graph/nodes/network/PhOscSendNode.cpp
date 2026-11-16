#include "scene/graph/nodes/network/PhOscSendNode.hpp"

#include "core/PhLog.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhOsc.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhOscSendNode::Impl {
  std::string host = "127.0.0.1";
  int port = 9000;
  std::string address = "/value";
  bool sendOnChange = true;

  PhUdpSocket socket;
  PhEndpoint target;
  bool ready = false;
  uint64_t sendSeen = 0;
  uint64_t valueSeen = 0;
  uint64_t argumentsSeen = 0;
};

PhOscSendNode::PhOscSendNode() : _impl(std::make_unique<Impl>()) {
  setName("OSC Send");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("send");
  addInput("value");
  addInput("arguments", "string");
  addOutput("success", "bool");
  addExecOutput("sent");
  addExecOutput("failed");
}

PhOscSendNode::~PhOscSendNode() = default;

const std::string &PhOscSendNode::host() const { return _impl->host; }
void PhOscSendNode::setHost(const std::string &host) {
  if (_impl->host == host)
    return;
  _impl->host = host;
  notifyPropertyChanged("host");
}
int PhOscSendNode::port() const { return _impl->port; }
void PhOscSendNode::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  notifyPropertyChanged("port");
}
const std::string &PhOscSendNode::address() const { return _impl->address; }
void PhOscSendNode::setAddress(const std::string &address) {
  if (_impl->address == address)
    return;
  _impl->address = address;
  notifyPropertyChanged("address");
}
bool PhOscSendNode::sendOnChange() const { return _impl->sendOnChange; }
void PhOscSendNode::setSendOnChange(bool send) {
  if (_impl->sendOnChange == send)
    return;
  _impl->sendOnChange = send;
  notifyPropertyChanged("sendOnChange");
}

void PhOscSendNode::onStart() {
  _impl->ready = false;
  _impl->sendSeen = findInput("send")->revision();
  _impl->valueSeen = findInput("value")->revision();
  _impl->argumentsSeen = findInput("arguments")->revision();
  PhIpAddress ip;
  if (auto literal = PhIpAddress::fromString(_impl->host)) {
    ip = *literal;
  } else {
    const auto resolved = PhIpAddress::resolve(_impl->host);
    if (resolved.empty()) {
      PH_LOG_WARN("OSC Send: cannot find the host '{}'", _impl->host);
      return;
    }
    ip = resolved.front();
  }
  _impl->target = PhEndpoint(ip, static_cast<uint16_t>(_impl->port));
  _impl->ready = _impl->socket.open(ip.family());
}

void PhOscSendNode::onStop() {
  _impl->socket.close();
  _impl->ready = false;
}

void PhOscSendNode::process() {
  const uint64_t pulse = findInput("send")->revision();
  const uint64_t value = findInput("value")->revision();
  const uint64_t arguments = findInput("arguments")->revision();
  const bool asked = pulse != _impl->sendSeen;
  const bool changed =
      value != _impl->valueSeen || arguments != _impl->argumentsSeen;
  _impl->sendSeen = pulse;
  _impl->valueSeen = value;
  _impl->argumentsSeen = arguments;
  if (asked || (_impl->sendOnChange && changed))
    send();
}

void PhOscSendNode::send() {
  bool ok = false;
  if (_impl->ready && !_impl->address.empty() &&
      _impl->address.front() == '/') {
    PhOscMessage message;
    message.address = _impl->address;
    const PhVariant words = findInput("arguments")->value();
    if (words.isValid() && !words.toString().empty())
      message.arguments = phOscParseArguments(words.toString());
    else if (const PhVariant v = findInput("value")->value(); v.isValid())
      message.arguments.push_back(v);
    const std::string packet = phOscEncode(message);
    ok = _impl->socket.sendTo(packet.data(), packet.size(), _impl->target) ==
         static_cast<long>(packet.size());
  }
  findOutput("success")->setValue(ok);
  trigger(ok ? "sent" : "failed");
}

PH_REGISTRATION {
  PhType<PhOscSendNode>("OscSendNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("OSC Send"))
      .property(
          "host", [](const PhOscSendNode &n) { return n.host(); },
          [](PhOscSendNode &n, const std::string &v) { n.setHost(v); })
      .meta(PhMeta::Description, "Where to send: an address or a host name.")
      .property(
          "port", [](const PhOscSendNode &n) { return n.port(); },
          [](PhOscSendNode &n, int v) { n.setPort(v); })
      .property(
          "address", [](const PhOscSendNode &n) { return n.address(); },
          [](PhOscSendNode &n, const std::string &v) { n.setAddress(v); })
      .meta(PhMeta::Description, "The OSC address of the message: /fader/1.")
      .property(
          "sendOnChange",
          [](const PhOscSendNode &n) { return n.sendOnChange(); },
          [](PhOscSendNode &n, bool v) { n.setSendOnChange(v); })
      .meta(PhMeta::Description,
            "Send whenever the value or the arguments change, not only on a "
            "send pulse.");
}
