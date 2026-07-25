#include "PhSerialReadNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhSerialServer.hpp"
#include <mutex>

struct PhSerialReadNode::Impl {
  std::string path;
  PhSerialConfig config;
  PhSerialServer *injected = nullptr;

  std::mutex mutex;
  std::string data;       // latest raw chunk
  std::string line;       // latest complete line
  std::string lineBuffer; // partial line accumulator

  PhSerialServer *server = nullptr;
  PhSerialServer::Subscription subscription = 0;
};

PhSerialReadNode::PhSerialReadNode() : _impl(std::make_unique<Impl>()) {
  setName("Serial Read");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("data", "string");
  addOutput("line", "string");
}

PhSerialReadNode::~PhSerialReadNode() = default;

const std::string &PhSerialReadNode::path() const { return _impl->path; }
void PhSerialReadNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

int PhSerialReadNode::baud() const { return _impl->config.baud; }
void PhSerialReadNode::setBaud(int baud) {
  if (_impl->config.baud == baud)
    return;
  _impl->config.baud = baud;
  notifyPropertyChanged("baud");
}

int PhSerialReadNode::dataBits() const { return _impl->config.dataBits; }
void PhSerialReadNode::setDataBits(int bits) {
  if (_impl->config.dataBits == bits)
    return;
  _impl->config.dataBits = bits;
  notifyPropertyChanged("dataBits");
}

PhSerialParity PhSerialReadNode::parity() const { return _impl->config.parity; }
void PhSerialReadNode::setParity(PhSerialParity parity) {
  if (_impl->config.parity == parity)
    return;
  _impl->config.parity = parity;
  notifyPropertyChanged("parity");
}

PhSerialStopBits PhSerialReadNode::stopBits() const {
  return _impl->config.stopBits;
}
void PhSerialReadNode::setStopBits(PhSerialStopBits stopBits) {
  if (_impl->config.stopBits == stopBits)
    return;
  _impl->config.stopBits = stopBits;
  notifyPropertyChanged("stopBits");
}

PhSerialFlowControl PhSerialReadNode::flowControl() const {
  return _impl->config.flowControl;
}
void PhSerialReadNode::setFlowControl(PhSerialFlowControl flow) {
  if (_impl->config.flowControl == flow)
    return;
  _impl->config.flowControl = flow;
  notifyPropertyChanged("flowControl");
}

void PhSerialReadNode::setSerialServer(PhSerialServer *server) {
  _impl->injected = server;
}

void PhSerialReadNode::onStart() {
  PhSerialServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().getSubsystem<PhSerialServer>();
  if (!server || _impl->path.empty())
    return;
  _impl->server = server;
  _impl->subscription = server->subscribe(
      _impl->path, _impl->config, [this](const std::string &chunk) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->data = chunk;
        for (char c : chunk) {
          if (c == '\n') {
            if (!_impl->lineBuffer.empty() && _impl->lineBuffer.back() == '\r')
              _impl->lineBuffer.pop_back();
            _impl->line = _impl->lineBuffer;
            _impl->lineBuffer.clear();
          } else {
            _impl->lineBuffer.push_back(c);
          }
        }
      });
}

void PhSerialReadNode::onStop() {
  PhSerialServer *server = _impl->server;
  const PhSerialServer::Subscription subscription = _impl->subscription;
  _impl->server = nullptr;
  _impl->subscription = 0;
  if (server && subscription)
    server->unsubscribe(subscription);
}

void PhSerialReadNode::process() {
  std::string data;
  std::string line;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    data = _impl->data;
    line = _impl->line;
  }
  auto outputs = getOutputs();
  if (outputs.size() >= 1)
    outputs[0]->setValue(PhVariant(data));
  if (outputs.size() >= 2)
    outputs[1]->setValue(PhVariant(line));
}

PH_REGISTRATION {
  PhType<PhSerialReadNode>("PhSerialReadNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Serial")
      .property(
          "path", [](const PhSerialReadNode &n) { return n.path(); },
          [](PhSerialReadNode &n, const std::string &v) { n.setPath(v); })
      .property_meta(PhMeta::Widget, "serialPort")
      .property(
          "baud", [](const PhSerialReadNode &n) { return n.baud(); },
          [](PhSerialReadNode &n, int v) { n.setBaud(v); })
      .property(
          "dataBits", [](const PhSerialReadNode &n) { return n.dataBits(); },
          [](PhSerialReadNode &n, int v) { n.setDataBits(v); })
      .property(
          "parity",
          [](const PhSerialReadNode &n) {
            return static_cast<int>(n.parity());
          },
          [](PhSerialReadNode &n, int v) {
            n.setParity(static_cast<PhSerialParity>(v));
          })
      .property_meta(PhMeta::Enum, "SerialParity")
      .property(
          "stopBits",
          [](const PhSerialReadNode &n) {
            return static_cast<int>(n.stopBits());
          },
          [](PhSerialReadNode &n, int v) {
            n.setStopBits(static_cast<PhSerialStopBits>(v));
          })
      .property_meta(PhMeta::Enum, "SerialStopBits")
      .property(
          "flowControl",
          [](const PhSerialReadNode &n) {
            return static_cast<int>(n.flowControl());
          },
          [](PhSerialReadNode &n, int v) {
            n.setFlowControl(static_cast<PhSerialFlowControl>(v));
          })
      .property_meta(PhMeta::Enum, "SerialFlowControl");
}
