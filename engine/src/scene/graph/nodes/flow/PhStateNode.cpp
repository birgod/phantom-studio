#include "scene/graph/nodes/flow/PhStateNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"

#include <algorithm>
#include <memory>

struct PhStateNode::Impl {
  PhGraphSignature signature;
  // Pins nothing declares any more, kept for their wires.
  std::vector<std::string> absent;
};

PhStateNode::PhStateNode() : PhStateNode("State") {}

PhStateNode::PhStateNode(const std::string &name)
    : PhGraphTaskNode(name), _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  // What a Task graph starts with; a file's take their place as it is read.
  clearContents();
  auto input = std::make_shared<PhGraphInputNode>();
  input->setPosition({-320.0f, 0.0f});
  addNode(std::move(input));
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setPosition({320.0f, 0.0f});
  addNode(std::move(output));
  declare(PhAbsentPin::Remove);
}

PhStateNode::~PhStateNode() = default;

const PhGraphSignature &PhStateNode::signature() const {
  return _impl->signature;
}

std::vector<std::string_view> PhStateNode::runOutputs() const {
  return phRunOutputs(PhGraphExecution::Task);
}

void PhStateNode::declare(PhAbsentPin absent) {
  PhGraphSignature &signature = _impl->signature;
  signature = {};
  if (const auto *input = inputNode()) {
    signature.description = input->description();
    signature.inputs = phGraphParameters(input->inputs());
    signature.timeout = input->timeout();
  }
  for (const auto *node : container().getNodes())
    if (const auto *output = dynamic_cast<const PhGraphOutputNode *>(node))
      for (auto &parameter : phGraphParameters(output->outputs()))
        if (std::ranges::none_of(signature.outputs, [&](const auto &known) {
              return known.name == parameter.name;
            }))
          signature.outputs.push_back(std::move(parameter));
  _impl->absent =
      syncTaskPins(phRunInputs(PhGraphExecution::Task), runOutputs(), absent);
  bindFaces();
}

// Read back, its pins are the file's: the declarations only tie them inside.
void PhStateNode::rebindInterface() { declare(PhAbsentPin::Keep); }

// Out of what it is being read from, a Graph Input says nothing yet.
void PhStateNode::contentsDeclared() {
  if (!isGoing())
    declare(PhAbsentPin::KeepWired);
}

PhDiagnostic PhStateNode::status() const {
  if (!inputNode())
    return PhDiagnostic::error(
        "It has no Graph Input to start from: put one in it.");
  if (const std::string why = phWhyNotRun(container(), true); !why.empty())
    return PhDiagnostic::error(why);
  if (!_impl->absent.empty()) {
    std::string names;
    for (const auto &name : _impl->absent)
      names += (names.empty() ? "" : ", ") + name;
    return PhDiagnostic::warning("Nothing in it declares " + names +
                                 " any more. Move or remove what is wired "
                                 "there.");
  }
  return PhDiagnostic::ok({});
}

void PhStateNode::process() { processTask(); }

PH_REGISTRATION {
  PhType<PhStateNode>("StateNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphTaskNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta("label", std::string("State"))
      .type_meta(PhMeta::Description,
                 "A Task written in place: open it to wire what it does from "
                 "its Graph Input's `started` to its Graph Output's `finish`, "
                 "and what it does when cancelled from `stopping`. In a State "
                 "Machine, one state.")
      .readonly_property("status", &PhStateNode::status)
      .meta(PhMeta::Description, "Whether it can run as it is.");
}
