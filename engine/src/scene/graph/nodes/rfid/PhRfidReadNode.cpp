#include "PhRfidReadNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhRfidServer.hpp"
#include <mutex>
#include <utility>

struct PhRfidReadNode::Impl {
  std::string readerId;
  PhRfidServer *injected = nullptr;

  std::mutex mutex;
  PhRfidTag tag;
  bool present = false;
  // Edges seen since the last process(). Counted rather than flagged so an
  // arrival and a departure between two frames both reach the graph.
  int detected = 0;
  int removed = 0;

  PhRfidServer *server = nullptr;
  PhRfidServer::Subscription subscription = 0;
};

PhRfidReadNode::PhRfidReadNode() : _impl(std::make_unique<Impl>()) {
  setName("RFID Read");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("uid", "string");
  addOutput("cardType", "string");
  addOutput("present", "bool");
  addExecOutput("detected");
  addExecOutput("removed");
}

PhRfidReadNode::~PhRfidReadNode() = default;

const std::string &PhRfidReadNode::reader() const { return _impl->readerId; }

void PhRfidReadNode::setReader(const std::string &readerId) {
  if (_impl->readerId == readerId)
    return;
  _impl->readerId = readerId;
  notifyPropertyChanged("reader");
}

void PhRfidReadNode::setRfidServer(PhRfidServer *server) {
  _impl->injected = server;
}

void PhRfidReadNode::onStart() {
  PhRfidServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().getSubsystem<PhRfidServer>();
  // A node that cannot do its job says so. Silence here is what "I put a card
  // on the reader and nothing happened" looks like from the outside, and it
  // points at nothing.
  if (!server) {
    PH_LOG_WARN("rfid: '{}' has no RFID server", getName());
    return;
  }
  if (_impl->readerId.empty()) {
    PH_LOG_WARN("rfid: '{}' has no reader selected", getName());
    return;
  }
  _impl->server = server;
  _impl->subscription = server->subscribe(
      _impl->readerId, [this](const PhRfidTag &tag, bool present) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        if (present)
          _impl->tag = tag;
        _impl->present = present;
        ++(present ? _impl->detected : _impl->removed);
      });
  if (_impl->subscription == 0) {
    PH_LOG_WARN("rfid: '{}' could not open reader '{}'", getName(),
                _impl->readerId);
    _impl->server = nullptr;
  }
}

void PhRfidReadNode::onStop() {
  PhRfidServer *server = _impl->server;
  const PhRfidServer::Subscription subscription = _impl->subscription;
  _impl->server = nullptr;
  _impl->subscription = 0;
  if (server && subscription)
    server->unsubscribe(subscription);

  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->present = false;
  _impl->detected = 0;
  _impl->removed = 0;
}

void PhRfidReadNode::process() {
  PhRfidTag tag;
  bool present;
  int detected, removed;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    tag = _impl->tag;
    present = _impl->present;
    detected = std::exchange(_impl->detected, 0);
    removed = std::exchange(_impl->removed, 0);
  }

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(tag.uid));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(tag.cardType));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(present));

  // Fired here rather than from the callback: the pins belong to the graph
  // thread, and this is the frame the values above became visible on.
  if (detected > 0)
    trigger("detected");
  if (removed > 0)
    trigger("removed");
}

PH_REGISTRATION {
  PhType<PhRfidReadNode>("RfidReadNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "RFID")
      .property(
          "reader", [](const PhRfidReadNode &n) { return n.reader(); },
          [](PhRfidReadNode &n, const std::string &v) { n.setReader(v); })
      .meta(PhMeta::Widget, "rfidReader");
}
