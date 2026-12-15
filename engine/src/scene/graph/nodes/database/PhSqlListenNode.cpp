#include "scene/graph/nodes/database/PhSqlListenNode.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/database/PhDatabaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <deque>

struct PhSqlListenNode::Impl {
  PhRef<PhDatabaseResource> database;
  std::string channel;

  std::unique_ptr<PhDatabaseListener> listener;
  std::deque<PhSqlNotification> arrived;
  PhSqlNotification last;
  std::string error;
  uint64_t receivedPulse = 0;

  void listen() {
    listener.reset();
    arrived.clear();
    if (const auto resource = database.shared())
      listener = resource->listen(channel);
    else
      error = "No database: choose a Database asset.";
  }
};

PhSqlListenNode::PhSqlListenNode() : _impl(std::make_unique<Impl>()) {
  setName("SQL Listen");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("channel", "string");
  addOutput("payload", "string");
  addOutput("error", "string");
  addExecOutput("received");
}

PhSqlListenNode::~PhSqlListenNode() = default;

PhRef<PhDatabaseResource> PhSqlListenNode::database() const {
  return _impl->database.shared();
}
void PhSqlListenNode::setDatabase(PhRef<PhDatabaseResource> database) {
  if (_impl->database.shared() == database.shared())
    return;
  _impl->database = database.shared();
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("database");
}

const std::string &PhSqlListenNode::channel() const { return _impl->channel; }
void PhSqlListenNode::setChannel(const std::string &channel) {
  if (_impl->channel == channel)
    return;
  _impl->channel = channel;
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("channel");
}

void PhSqlListenNode::onStart() {
  PhGraphNode::onStart();
  _impl->error.clear();
  _impl->listen();
}

void PhSqlListenNode::onStop() {
  _impl->listener.reset();
  _impl->arrived.clear();
  PhGraphNode::onStop();
}

bool PhSqlListenNode::needsGraphTick() const {
  return _impl->listener != nullptr;
}

void PhSqlListenNode::process() {
  if (_impl->listener) {
    for (auto &notification : _impl->listener->take())
      _impl->arrived.push_back(std::move(notification));
    _impl->error = _impl->listener->error();
  }
  if (!_impl->arrived.empty()) {
    _impl->last = std::move(_impl->arrived.front());
    _impl->arrived.pop_front();
    ++_impl->receivedPulse;
  }
  findOutput("channel")->setValue(PhVariant(_impl->last.channel));
  findOutput("payload")->setValue(PhVariant(_impl->last.payload));
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (_impl->receivedPulse > 0)
    findOutput("received")->setValue(PhVariant(_impl->receivedPulse));
}

PH_REGISTRATION {
  PhType<PhSqlListenNode>("SqlListenNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Database")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta("label", std::string("SQL Listen"))
      .type_meta(PhMeta::Description,
                 "Fires when the database sends a notification on a channel "
                 "(PostgreSQL's NOTIFY, or SELECT pg_notify(channel, "
                 "payload)), with its payload.")
      .property("database", &PhSqlListenNode::database,
                &PhSqlListenNode::setDatabase)
      .meta(PhMeta::Description, "The Database asset to listen on.")
      .property(
          "channel", [](const PhSqlListenNode &n) { return n.channel(); },
          [](PhSqlListenNode &n, const std::string &v) { n.setChannel(v); })
      .meta(PhMeta::Description,
            "The channel, matched exactly: NOTIFY lower-cases an unquoted "
            "name, pg_notify() does not.");
}
