#include "scene/graph/nodes/network/PhUdpReceiveNode.hpp"

#include "PhEngine.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhNetworkServer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
#include <mutex>
#include <string>

struct PhUdpReceiveNode::Impl {
  int port = 9000;
  PhNetworkServer *injected = nullptr;

  std::mutex mutex;
  std::string data;
  std::string from;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;
};

PhUdpReceiveNode::PhUdpReceiveNode() : _impl(std::make_unique<Impl>()) {
  setName("UDP Receive");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("data", "string");
  addOutput("from", "string");
}

PhUdpReceiveNode::~PhUdpReceiveNode() = default;

int PhUdpReceiveNode::port() const { return _impl->port; }

void PhUdpReceiveNode::setPort(int port) {
  if (_impl->port == port) {
    return;
  }
  _impl->port = port;
  notifyPropertyChanged("port");
}

void PhUdpReceiveNode::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhUdpReceiveNode::onStart() {
  PhNetworkServer *server =
      _impl->injected
          ? _impl->injected
          : PhEngine::getInstance().findSubsystem<PhNetworkServer>();
  if (!server) {
    return;
  }
  _impl->server = server;
  _impl->subscription = server->subscribeUdp(
      static_cast<uint16_t>(_impl->port),
      [this](const std::string &data, const PhEndpoint &from) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->data = data;
        _impl->from = from.toString();
      });
}

void PhUdpReceiveNode::onStop() {
  // Unsubscribe without holding the node mutex (the receive callback takes it).
  PhNetworkServer *server = _impl->server;
  const PhNetworkServer::UdpSubscription subscription = _impl->subscription;
  _impl->server = nullptr;
  _impl->subscription = 0;
  if (server && subscription) {
    server->unsubscribeUdp(subscription);
  }
}

void PhUdpReceiveNode::process() {
  std::string data;
  std::string from;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    data = _impl->data;
    from = _impl->from;
  }
  auto outputs = getOutputs();
  if (outputs.size() >= 1) {
    outputs[0]->setValue(PhVariant(data));
  }
  if (outputs.size() >= 2) {
    outputs[1]->setValue(PhVariant(from));
  }
}

PH_REGISTRATION {
  PhType<PhUdpReceiveNode>("UdpReceiveNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .property(
          "port", [](const PhUdpReceiveNode &n) { return n.port(); },
          [](PhUdpReceiveNode &n, int v) { n.setPort(v); });
}
