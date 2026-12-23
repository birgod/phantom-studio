#include "graph/nodes/variables/PhOscQueryNode.hpp"

#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhOscQueryResource.hpp"

struct PhOscQueryNode::Impl {
  PhRef<PhOscQueryResource> server;
  // Taken here, not by the base class: that has it as long as the scene is
  // open, and others are to be let in only while it plays.
  PhLease<PhOscQueryResource> use;
  bool started = false;

  void serve() {
    try {
      use = PhLease(started ? server.shared() : nullptr);
    } catch (const std::exception &e) {
      use.reset();
      PH_LOG_ERROR("OSC Query: '{}' did not come up: {}", server->name(),
                   e.what());
    }
  }
};

PhOscQueryNode::PhOscQueryNode() : _impl(std::make_unique<Impl>()) {
  setName("OSC Query");
  // Every frame: a program connects, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("clients", "number");
  addOutput("error", "string");
}

PhOscQueryNode::~PhOscQueryNode() = default;

PhRef<PhOscQueryResource> PhOscQueryNode::server() const {
  return _impl->server;
}
void PhOscQueryNode::setServer(PhRef<PhOscQueryResource> server) {
  if (_impl->server.get() == server.get())
    return;
  _impl->server = std::move(server);
  _impl->serve();
  notifyPropertyChanged("server");
}

void PhOscQueryNode::onStart() {
  PhGraphNode::onStart();
  _impl->started = true;
  _impl->serve();
}

void PhOscQueryNode::onStop() {
  _impl->started = false;
  _impl->serve();
  PhGraphNode::onStop();
}

bool PhOscQueryNode::needsGraphTick() const {
  return static_cast<bool>(_impl->server);
}

void PhOscQueryNode::process() {
  std::string error;
  double clients = 0.0;
  if (_impl->server) {
    const PhDiagnostic status = _impl->server->status();
    if (status.severity == PhSeverity::Error)
      error = status.message;
    clients = _impl->server->clients();
  } else {
    error = "Nothing to serve: choose an OSC Query asset.";
  }
  const auto say = [this](const char *pin, const PhVariant &value) {
    if (auto *output = findOutput(pin); !(output->value() == value))
      output->setValue(value);
  };
  say("clients", PhVariant(clients));
  say("error", PhVariant(error));
}

PH_REGISTRATION {
  using N = PhOscQueryNode;
  PhType<N>("OscQueryNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "OSC Query")
      .typeMeta(PhMeta::Description,
                "Serves the variables of an OSC Query asset to other programs "
                "while the graph plays: they find, read and set them.")
      .property("server", &N::server, &N::setServer)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description, "The OSC Query asset.");
}