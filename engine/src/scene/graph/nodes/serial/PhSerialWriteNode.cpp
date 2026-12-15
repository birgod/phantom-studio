#include "scene/graph/nodes/serial/PhSerialWriteNode.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "serial/PhSerialServer.hpp"

#include <cstdint>

struct PhSerialWriteNode::Impl {
  std::string path;
  PhSerialConfig config;
  bool appendNewline = true;
  PhSerialServer *injected = nullptr;

  PhSerialServer *server = nullptr;
  PhSerialServer::Subscription hold = 0; // keeps the port open for writing
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhSerialWriteNode::PhSerialWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("Serial Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("data", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhSerialWriteNode::~PhSerialWriteNode() = default;

const std::string &PhSerialWriteNode::path() const { return _impl->path; }
void PhSerialWriteNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

int PhSerialWriteNode::baud() const { return _impl->config.baud; }
void PhSerialWriteNode::setBaud(int baud) {
  if (_impl->config.baud == baud)
    return;
  _impl->config.baud = baud;
  notifyPropertyChanged("baud");
}

bool PhSerialWriteNode::appendNewline() const { return _impl->appendNewline; }
void PhSerialWriteNode::setAppendNewline(bool append) {
  if (_impl->appendNewline == append)
    return;
  _impl->appendNewline = append;
  notifyPropertyChanged("appendNewline");
}

void PhSerialWriteNode::setSerialServer(PhSerialServer *server) {
  _impl->injected = server;
}

void PhSerialWriteNode::onStart() {
  PhSerialServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().findSubsystem<PhSerialServer>();
  if (!server || _impl->path.empty())
    return;
  _impl->server = server;
  // Hold the port open with a no-op reader so send() has a target even when no
  // PhSerialReadNode shares this path.
  _impl->hold =
      server->subscribe(_impl->path, _impl->config, [](const std::string &) {});
}

void PhSerialWriteNode::onStop() {
  PhSerialServer *server = _impl->server;
  const PhSerialServer::Subscription hold = _impl->hold;
  _impl->server = nullptr;
  _impl->hold = 0;
  if (server && hold)
    server->unsubscribe(hold);
}

void PhSerialWriteNode::process() {
  _impl->success = false;
  auto ins = getInputs();
  if (_impl->server && ins.size() >= 2) {
    const auto value = ins[1]->value();
    if (value.isValid()) {
      std::string data = value.toString();
      if (!data.empty()) {
        if (_impl->appendNewline)
          data.push_back('\n');
        _impl->success = _impl->server->send(_impl->path, data);
      }
    }
  }
  publishResult();
}

void PhSerialWriteNode::publishResult() {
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
  PhType<PhSerialWriteNode>("SerialWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Serial")
      .property(
          "path", [](const PhSerialWriteNode &n) { return n.path(); },
          [](PhSerialWriteNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Widget, "serialPort")
      .property(
          "baud", [](const PhSerialWriteNode &n) { return n.baud(); },
          [](PhSerialWriteNode &n, int v) { n.setBaud(v); })
      .property(
          "appendNewline",
          [](const PhSerialWriteNode &n) { return n.appendNewline(); },
          [](PhSerialWriteNode &n, bool v) { n.setAppendNewline(v); });
}
