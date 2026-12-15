#include "scene/graph/nodes/network/PhTcpServerNode.hpp"

#include "PhEngine.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhTcpStream.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphTriggerState.hpp"

#include <cstdint>
#include <mutex>
#include <string>

struct PhTcpServerNode::Impl {
  int port = 9000;

  PhNetworkServer *injected = nullptr;
  PhNetworkServer *server = nullptr;
  std::unique_ptr<PhTcpListener> listener;
  PhTcpStream stream;

  std::mutex mutex;
  std::string received;
  bool hasReceived = false;

  PhGraphTriggerState trigger;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhTcpServerNode::PhTcpServerNode() : _impl(std::make_unique<Impl>()) {
  setName("TCP Server");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("data", "string");
  addOutput("data", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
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

void PhTcpServerNode::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhTcpServerNode::onStart() {
  _impl->hasReceived = false;
  _impl->trigger.reset();
  _impl->success = false;

  PhNetworkServer *server =
      _impl->injected
          ? _impl->injected
          : PhEngine::getInstance().findSubsystem<PhNetworkServer>();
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
  const bool fire = !ins.empty() && _impl->trigger.detect(ins[0]->value());

  if (fire) {
    _impl->success = false;
    if (ins.size() > 1 && ins[1]->value().isValid()) {
      const std::string data = ins[1]->value().toString();
      if (!data.empty()) {
        _impl->success = _impl->stream.sendLine(data);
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

bool PhTcpServerNode::needsGraphTick() const { return true; }

void PhTcpServerNode::publishSendResult() {
  ++(_impl->success ? _impl->donePulse : _impl->failedPulse);

  auto outs = getOutputs();
  if (outs.size() > 1) {
    outs[1]->setValue(PhVariant(_impl->success));
  }
  if (outs.size() > 2 && _impl->donePulse > 0) {
    outs[2]->setValue(_impl->donePulse);
  }
  if (outs.size() > 3 && _impl->failedPulse > 0) {
    outs[3]->setValue(_impl->failedPulse);
  }
}

PH_REGISTRATION {
  PhType<PhTcpServerNode>("TcpServerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .property(
          "port", [](const PhTcpServerNode &n) { return n.port(); },
          [](PhTcpServerNode &n, int v) { n.setPort(v); });
}
