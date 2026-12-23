#include "graph/nodes/network/PhWakeOnLanNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhWakeOnLan.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>

struct PhWakeOnLanNode::Impl {
  std::vector<std::string> macAddresses;
  std::string address;
  int port = PhWakeOnLan::kPort;

  std::string error;

  // Wakes them all, whichever of them fail; what went wrong with those.
  std::string wake() const {
    std::optional<PhIpAddress> to;
    if (!address.empty() && !(to = PhIpAddress::fromString(address)))
      return "'" + address + "' is not an IP address";
    if (macAddresses.empty())
      return "no computer to wake: give its MAC address";

    std::string failed;
    for (const std::string &text : macAddresses) {
      const auto mac = PhWakeOnLan::parseMac(text);
      const auto udpPort = static_cast<uint16_t>(port);
      const std::string error =
          !mac ? "'" + text + "' is not a MAC address (aa:bb:cc:dd:ee:ff)"
          : to ? PhWakeOnLan::send(*mac, *to, udpPort)
               : PhWakeOnLan::broadcast(*mac, udpPort);
      if (!error.empty())
        failed += (failed.empty() ? "" : "; ") + error;
    }
    return failed;
  }
};

PhWakeOnLanNode::PhWakeOnLanNode() : _impl(std::make_unique<Impl>()) {
  setName("Wake On LAN");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhWakeOnLanNode::~PhWakeOnLanNode() = default;

const std::vector<std::string> &PhWakeOnLanNode::macAddresses() const {
  return _impl->macAddresses;
}
void PhWakeOnLanNode::setMacAddresses(
    const std::vector<std::string> &addresses) {
  if (_impl->macAddresses == addresses)
    return;
  _impl->macAddresses = addresses;
  notifyPropertyChanged("macAddresses");
}

const std::string &PhWakeOnLanNode::address() const { return _impl->address; }
void PhWakeOnLanNode::setAddress(const std::string &address) {
  if (_impl->address == address)
    return;
  _impl->address = address;
  notifyPropertyChanged("address");
}

int PhWakeOnLanNode::port() const { return _impl->port; }
void PhWakeOnLanNode::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_impl->port == port)
    return;
  _impl->port = port;
  notifyPropertyChanged("port");
}

std::string PhWakeOnLanNode::failureMessage() const { return _impl->error; }

void PhWakeOnLanNode::process() {
  _impl->error = _impl->wake();
  findOutput("error")->setValue(PhVariant(_impl->error));
  trigger(_impl->error.empty() ? "done" : "failed");
}

PH_REGISTRATION {
  PhType<PhWakeOnLanNode>("WakeOnLanNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Description,
                "Wakes computers by the network (Wake-on-LAN) when triggered. "
                "They need it turned on in their firmware and network card. "
                "None answers: `done` says the packets went out.")
      .property("macAddresses", &PhWakeOnLanNode::macAddresses,
                &PhWakeOnLanNode::setMacAddresses)
      .meta(PhMeta::Description,
            "The hardware addresses of the network cards of the computers to "
            "wake (aa:bb:cc:dd:ee:ff).")
      .property("address", &PhWakeOnLanNode::address,
                &PhWakeOnLanNode::setAddress)
      .meta(PhMeta::Description,
            "The IP address it is sent to: empty for every network this "
            "computer is on, or the broadcast address of one "
            "(192.168.1.255).")
      .property("port", &PhWakeOnLanNode::port, &PhWakeOnLanNode::setPort)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 65535.0)
      .meta(PhMeta::Description, "The UDP port, 9 or 7 by custom.");
}
