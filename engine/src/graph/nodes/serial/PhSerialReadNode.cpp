#include "graph/nodes/serial/PhSerialReadNode.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "serial/PhSerialServer.hpp"

#include <deque>
#include <mutex>
#include <optional>
#include <utility>

namespace {
// What is held for a graph that has not taken it yet: a stopped scene, a
// stalled step. Past these the oldest goes.
constexpr size_t kMostBytes = 16 * 1024 * 1024;
constexpr size_t kMostLines = 256;
// A line with no end in sight is not a line: binary data, a wrong baud rate.
constexpr size_t kLongestLine = 64 * 1024;
} // namespace

struct PhSerialReadNode::Impl {
  std::string path;
  PhSerialConfig config;
  PhSerialServer *injected = nullptr;

  std::mutex mutex;
  std::string data;              // every byte since the last step
  std::deque<std::string> lines; // complete lines not yet given out
  std::string lineBuffer;        // partial line accumulator
  bool overlong = false;         // skipping to the end of a line too long

  PhSerialServer *server = nullptr;
  PhSerialServer::Subscription subscription = 0;
};

PhSerialReadNode::PhSerialReadNode() : _impl(std::make_unique<Impl>()) {
  setName("Serial Read");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("data", "string");
  addOutput("line", "string");
  addExecOutput("received");
  addExecOutput("lineReceived");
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
                      : PhEngine::instance().findSubsystem<PhSerialServer>();
  if (!server || _impl->path.empty())
    return;
  _impl->server = server;
  _impl->subscription = server->subscribe(
      _impl->path, _impl->config, [this](const std::string &chunk) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        Impl &impl = *_impl;
        impl.data += chunk;
        if (impl.data.size() > kMostBytes)
          impl.data.erase(0, impl.data.size() - kMostBytes);
        for (char c : chunk) {
          if (c == '\n') {
            if (!impl.lineBuffer.empty() && impl.lineBuffer.back() == '\r')
              impl.lineBuffer.pop_back();
            if (!impl.overlong)
              impl.lines.push_back(std::move(impl.lineBuffer));
            impl.lineBuffer.clear();
            impl.overlong = false;
            if (impl.lines.size() > kMostLines)
              impl.lines.pop_front();
          } else if (impl.overlong) {
            continue;
          } else if (impl.lineBuffer.size() < kLongestLine) {
            impl.lineBuffer.push_back(c);
          } else {
            impl.lineBuffer.clear();
            impl.overlong = true;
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
  std::optional<std::string> line;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    data = std::exchange(_impl->data, std::string());
    if (!_impl->lines.empty()) {
      line = std::move(_impl->lines.front());
      _impl->lines.pop_front();
    }
  }
  // The pulses say something came, so the same bytes twice are heard twice.
  if (!data.empty()) {
    findOutput("data")->setValue(PhVariant(std::move(data)));
    trigger("received");
  }
  if (line) {
    findOutput("line")->setValue(PhVariant(std::move(*line)));
    trigger("lineReceived");
  }
}

PH_REGISTRATION {
  PhType<PhSerialReadNode>("SerialReadNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Serial")
      .type_meta(PhMeta::LiveOnly, true)
      .property("path", &PhSerialReadNode::path, &PhSerialReadNode::setPath)
      .meta(PhMeta::Widget, "serialPort")
      .property("baud", &PhSerialReadNode::baud, &PhSerialReadNode::setBaud)
      .property("dataBits", &PhSerialReadNode::dataBits,
                &PhSerialReadNode::setDataBits)
      .property("parity", &PhSerialReadNode::parity,
                &PhSerialReadNode::setParity)
      .meta(PhMeta::Enum, "SerialParity")
      .property("stopBits", &PhSerialReadNode::stopBits,
                &PhSerialReadNode::setStopBits)
      .meta(PhMeta::Enum, "SerialStopBits")
      .property("flowControl", &PhSerialReadNode::flowControl,
                &PhSerialReadNode::setFlowControl)
      .meta(PhMeta::Enum, "SerialFlowControl");
}
