#include "graph/nodes/flow/PhFailNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <utility>

struct PhFailNode::Impl {
  std::string message;
  std::string said;
  uint64_t seen = 0;
};

PhFailNode::PhFailNode() : _impl(std::make_unique<Impl>()) {
  setName("Fail");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecOutput("failed");
}

PhFailNode::~PhFailNode() = default;

const std::string &PhFailNode::message() const { return _impl->message; }
void PhFailNode::setMessage(const std::string &message) {
  if (_impl->message == message)
    return;
  _impl->message = message;
  syncHoles({_impl->message});
  notifyPropertyChanged("message");
}

std::string PhFailNode::failureMessage() const { return _impl->said; }

void PhFailNode::process() {
  const uint64_t seen = findInput("in")->revision();
  if (std::exchange(_impl->seen, seen) == seen)
    return;
  _impl->said = filled(_impl->message);
  trigger("failed");
}

PH_REGISTRATION {
  PhType<PhFailNode>("FailNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta(
          PhMeta::Description,
          "Fails on purpose, when what came is not what the graph can "
          "go on with: the run, the Graph node or the For Each item it is in "
          "ends here with the message.")
      .property("message", &PhFailNode::message, &PhFailNode::setMessage)
      .meta(PhMeta::TextTemplate)
      .meta(PhMeta::Description, "Why, as the failure says it.");
}
