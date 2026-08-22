#include "PhRfidAccessNode.hpp"
#include "PhEngine.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhRfidServer.hpp"

struct PhRfidAccessNode::Impl {
  std::string readerId;
  PhRfidKey key;
  PhRfidServer *injected = nullptr;

  PhRfidServer *server = nullptr;
  PhRfidServer::Subscription claim = 0;

  // Snapshot taken on the graph thread, read by the worker.
  std::string jobReader;
  PhRfidKeyBytes jobKey;
  PhRfidTag jobTag;
};

PhRfidAccessNode::PhRfidAccessNode() : _impl(std::make_unique<Impl>()) {}

PhRfidAccessNode::~PhRfidAccessNode() = default;

const std::string &PhRfidAccessNode::reader() const { return _impl->readerId; }
void PhRfidAccessNode::setReader(const std::string &readerId) {
  if (_impl->readerId == readerId)
    return;
  _impl->readerId = readerId;
  notifyPropertyChanged("reader");
}

const std::string &PhRfidAccessNode::keyName() const { return _impl->key.name; }
void PhRfidAccessNode::setKeyName(const std::string &name) {
  if (_impl->key.name == name)
    return;
  _impl->key.name = name;
  notifyPropertyChanged("keyName");
}

PhRfidKeyKind PhRfidAccessNode::keyKind() const { return _impl->key.kind; }
void PhRfidAccessNode::setKeyKind(PhRfidKeyKind kind) {
  if (_impl->key.kind == kind)
    return;
  _impl->key.kind = kind;
  notifyPropertyChanged("keyKind");
}

void PhRfidAccessNode::setRfidServer(PhRfidServer *server) {
  _impl->injected = server;
}

void PhRfidAccessNode::onStart() {
  PhAsyncGraphNode::onStart();
  PhRfidServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().getSubsystem<PhRfidServer>();
  if (!server) {
    PH_LOG_WARN("rfid: '{}' has no RFID server", getName());
    return;
  }
  if (_impl->readerId.empty()) {
    PH_LOG_WARN("rfid: '{}' has no reader selected", getName());
    return;
  }
  _impl->server = server;
  // A claim with no callback: this node does not watch for tags, it only needs
  // the reader to stay open for as long as the graph runs.
  _impl->claim = server->subscribe(_impl->readerId);
  if (_impl->claim == 0) {
    PH_LOG_WARN("rfid: '{}' could not open reader '{}'", getName(),
                _impl->readerId);
    _impl->server = nullptr;
  }
}

void PhRfidAccessNode::onStop() {
  PhRfidServer *server = _impl->server;
  const PhRfidServer::Subscription claim = _impl->claim;
  _impl->server = nullptr;
  _impl->claim = 0;
  if (server && claim)
    server->unsubscribe(claim);
  PhAsyncGraphNode::onStop();
}

bool PhRfidAccessNode::snapshotAccess() {
  if (!_impl->server || _impl->readerId.empty())
    return false;
  _impl->jobReader = _impl->readerId;
  // Resolved here, on the graph thread: the settings are the graph thread's to
  // read, and the worker must never be handed a name to look up.
  _impl->jobKey = _impl->server->resolveKey(_impl->key);
  _impl->jobTag = PhRfidTag{};
  _impl->server->currentTag(_impl->readerId, _impl->jobTag);
  return true;
}

const PhRfidTag &PhRfidAccessNode::snapshotTag() const { return _impl->jobTag; }

const PhRfidKeyBytes &PhRfidAccessNode::snapshotKey() const {
  return _impl->jobKey;
}

bool PhRfidAccessNode::onReader(const std::function<void(PhRfidReader &)> &fn) {
  return _impl->server && _impl->server->runOnReader(_impl->jobReader, fn);
}

PH_REGISTRATION {
  PhType<PhRfidAccessNode>("RfidAccessNode")
      .module("SceneGraph")
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "RFID")
      .property(
          "reader", [](const PhRfidAccessNode &n) { return n.reader(); },
          [](PhRfidAccessNode &n, const std::string &v) { n.setReader(v); })
      .meta(PhMeta::Widget, "rfidReader")
      .property(
          "keyName", [](const PhRfidAccessNode &n) { return n.keyName(); },
          [](PhRfidAccessNode &n, const std::string &v) { n.setKeyName(v); })
      .meta(PhMeta::Description,
            "Names a key in the RFID settings. Empty uses the factory default.")
      .property(
          "keyKind",
          [](const PhRfidAccessNode &n) {
            return static_cast<int>(n.keyKind());
          },
          [](PhRfidAccessNode &n, int v) {
            n.setKeyKind(static_cast<PhRfidKeyKind>(v));
          })
      .meta(PhMeta::Enum, "RfidKeyKind");
}
