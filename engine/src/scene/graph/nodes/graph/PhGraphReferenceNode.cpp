#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneIdRemap.hpp"
#include "scene/graph/PhGraphArchive.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/nodes/graph/PhGraphCallNode.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/run/PhGraphLibrary.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"

#include <algorithm>
#include <utility>

namespace {

PhGraphLibrary *library() {
  auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>();
  return runs ? &runs->library() : nullptr;
}

std::string listed(const std::vector<std::string> &names) {
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : ", ") + name;
  return text;
}

bool declareTheSame(const std::vector<PhGraphParameter> &a,
                    const std::vector<PhGraphParameter> &b) {
  return std::ranges::equal(a, b, [](const auto &x, const auto &y) {
    return x.name == y.name && x.type == y.type;
  });
}

} // namespace

struct PhGraphReferenceNode::Impl {
  std::string asset;
  std::shared_ptr<const PhGraphDefinition> definition;
  uint64_t stamp = 0;
  bool built = false;
  // What keeps it from being what its graph is.
  std::string error;
  // Pins the graph no longer has, kept for their wires.
  std::vector<std::string> absent;
};

PhGraphReferenceNode::PhGraphReferenceNode()
    : PhGroupNode("Graph"), _impl(std::make_unique<Impl>()) {
  clearContents();
}

PhGraphReferenceNode::~PhGraphReferenceNode() = default;

const std::string &PhGraphReferenceNode::asset() const { return _impl->asset; }

void PhGraphReferenceNode::setAsset(const std::string &graph) {
  if (_impl->asset == graph)
    return;
  _impl->asset = graph;
  _impl->built = false;
  if (getGraph())
    getGraph()->refreshParts();
  notifyPropertyChanged("graph");
}

std::string PhGraphReferenceNode::graphChoices() const {
  return PhGraphLibrary::choices();
}

PhDiagnostic PhGraphReferenceNode::status() const {
  if (_impl->asset.empty())
    return PhDiagnostic::info("Choose a graph.");
  if (!_impl->error.empty())
    return PhDiagnostic::error(_impl->error);
  if (!_impl->absent.empty())
    return PhDiagnostic::warning(
        "The graph no longer has: " + listed(_impl->absent) +
        ". Move or remove what is wired there.");
  return PhDiagnostic::ok({});
}

void PhGraphReferenceNode::setGraph(PhGraphScene *graph) {
  PhGroupNode::setGraph(graph);
  // Out of a graph it was not brought up to date.
  auto *graphs = library();
  if (graph &&
      (!_impl->built || (graphs && !_impl->asset.empty() &&
                         graphs->stampOf(_impl->asset) != _impl->stamp)))
    build();
}

void PhGraphReferenceNode::readPins() {
  auto *graphs = library();
  if (!graphs || _impl->asset.empty())
    return;
  _impl->definition = graphs->latest(_impl->asset);
  if (_impl->definition->error.empty())
    syncPins(PhAbsentPin::Keep);
}

bool PhGraphReferenceNode::refresh() {
  auto *graphs = library();
  if (!getGraph() || !graphs)
    return false;
  if (_impl->built &&
      (_impl->asset.empty() || graphs->stampOf(_impl->asset) == _impl->stamp))
    return false;
  build();
  dropAbsentPins();
  return true;
}

bool PhGraphReferenceNode::isInsideItself(const std::string &assetId) const {
  for (const PhGroupNode *group = getParent(); group;
       group = group->getParent())
    if (const auto *part = dynamic_cast<const PhGraphReferenceNode *>(group);
        part && part->_impl->definition &&
        part->_impl->definition->assetId == assetId)
      return true;
  return false;
}

void PhGraphReferenceNode::syncPins(PhAbsentPin absent) {
  const PhGraphDefinition &definition = *_impl->definition;
  const bool called = definition.execution == PhGraphExecution::PerEvent;
  if (called) {
    if (!findInput("start"))
      addExecInput("start");
    if (!findOutput("error"))
      addOutput("error", "string");
    for (const char *name : {"done", "failed"})
      if (!findOutput(name))
        addExecOutput(name);
  }
  using Names = std::vector<std::string_view>;
  _impl->absent = phSyncParameterPorts(
      *this, PhGraphPortDirection::Input, definition.signature.inputs,
      called ? Names{"start"} : Names{}, absent);
  const auto outputs = phSyncParameterPorts(
      *this, PhGraphPortDirection::Output, definition.signature.outputs,
      called ? Names{"error", "done", "failed"} : Names{}, absent);
  _impl->absent.insert(_impl->absent.end(), outputs.begin(), outputs.end());
}

void PhGraphReferenceNode::dropAbsentPins() {
  // Without its graph it keeps what it had.
  if (_impl->definition && !_impl->definition->assetId.empty() &&
      _impl->definition->error.empty())
    syncPins(PhAbsentPin::KeepWired);
}

// A graph that is called may have a call going on, which making its node again
// would lose. It reads the file itself, so a change to what is inside needs
// nothing here.
bool PhGraphReferenceNode::keepsItsCall() {
  auto *graphs = library();
  const auto former = _impl->definition;
  if (!graphs || _impl->asset.empty() || !former || former->assetId.empty() ||
      !_impl->error.empty() ||
      former->execution != PhGraphExecution::PerEvent ||
      container().getNodeCount() == 0)
    return false;
  const auto now = graphs->find(_impl->asset);
  if (now->assetId != former->assetId || !now->error.empty() ||
      now->execution != former->execution ||
      !declareTheSame(now->signature.inputs, former->signature.inputs) ||
      !declareTheSame(now->signature.outputs, former->signature.outputs))
    return false;
  _impl->definition = now;
  _impl->stamp = graphs->stampOf(_impl->asset);
  return true;
}

void PhGraphReferenceNode::build() {
  _impl->built = true;
  if (keepsItsCall())
    return;
  clearSlots();
  clearContents();
  auto *graphs = library();
  _impl->error.clear();
  _impl->definition = graphs && !_impl->asset.empty()
                          ? graphs->find(_impl->asset)
                          : std::make_shared<const PhGraphDefinition>();
  _impl->stamp = graphs ? graphs->stampOf(_impl->asset) : 0;
  const PhGraphDefinition &definition = *_impl->definition;
  if (_impl->asset.empty())
    return;
  _impl->error = definition.error;
  // Gone for now, perhaps: the pins and what is wired to them stay.
  if (!_impl->error.empty())
    return;
  const bool called = definition.execution == PhGraphExecution::PerEvent;
  if (!called && isInsideItself(definition.assetId)) {
    _impl->error = "\"" + definition.name +
                   "\" has itself inside it, which would never end.";
    return;
  }

  const PhGraphSignature &signature = definition.signature;
  syncPins(PhAbsentPin::Keep);

  const auto addFace = [&](PhGraphPort *outside, PhGraphPort *inside) {
    if (!outside || !inside)
      return;
    PhGraphInterfaceSlot slot;
    slot.id = outside->getId();
    slot.name = outside->getName();
    slot.dataType = outside->dataType();
    slot.kind = outside->kind();
    slot.direction = outside->direction();
    slot.externalPortId = outside->getId();
    slot.proxyPortId = inside->getId();
    restoreSlot(slot);
  };

  if (called) {
    // One node that calls it, between the two anchors a group has.
    ensureAnchors();
    auto call = std::make_shared<PhGraphCallNode>();
    call->setName(getName());
    call->setAsset(_impl->asset, signature);
    PhGraphNode *caller = addNode(std::move(call));
    for (auto *outside : getInputs())
      if (auto *pin = caller->findInput(outside->getName())) {
        auto *anchor = inputAnchor()->addOutput(
            outside->getName(), outside->dataType(), outside->kind());
        container().connect(anchor, pin);
        addFace(outside, anchor);
      }
    for (auto *outside : getOutputs())
      if (auto *pin = caller->findOutput(outside->getName())) {
        auto *anchor = outputAnchor()->addInput(
            outside->getName(), outside->dataType(), outside->kind());
        container().connect(pin, anchor);
        addFace(outside, anchor);
      }
  } else {
    PhArchive archive = definition.archive;
    PhSceneIdRemap::freshen(archive);
    PhGraphArchive::fillGroup(*this, archive);
    const PhGraphNode *input = nullptr;
    std::vector<const PhGraphNode *> outputs;
    for (const auto *node : std::as_const(*this).container().getNodes()) {
      if (!input && dynamic_cast<const PhGraphInputNode *>(node))
        input = node;
      if (dynamic_cast<const PhGraphOutputNode *>(node))
        outputs.push_back(node);
      // What is wrong in a part of it is wrong with it.
      if (const auto *part = dynamic_cast<const PhGraphReferenceNode *>(node);
          part && _impl->error.empty() && !part->_impl->error.empty())
        _impl->error = part->getName() + ": " + part->_impl->error;
    }
    if (input)
      for (const auto &parameter : signature.inputs)
        addFace(findInput(parameter.name), input->findOutput(parameter.name));
    for (const auto &parameter : signature.outputs)
      for (const auto *node : outputs)
        if (auto *inside = node->findInput(parameter.name)) {
          addFace(findOutput(parameter.name), inside);
          break;
        }
  }
  notifyPropertyChanged("status");
}

const PhGraphParameter *
PhGraphReferenceNode::input(const std::string &name) const {
  return _impl->definition ? _impl->definition->signature.input(name) : nullptr;
}

PhVariant
PhGraphReferenceNode::slotFallback(const PhGraphInterfaceSlot &slot) const {
  const auto *parameter = input(slot.name);
  return parameter ? parameter->fallback : PhVariant();
}

PH_REGISTRATION {
  PhType<PhGraphReferenceNode>("GraphReferenceNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGroupNode>()
      .type_meta(PhMeta::Category, "Graph")
      .type_meta("label", std::string("Graph"))
      .type_meta(PhMeta::Description,
                 "Another graph of the project as one node: what its Graph "
                 "Input and Outputs declare are the pins. Every node that is "
                 "that graph follows it as it is saved.")
      .method("graphChoices", &PhGraphReferenceNode::graphChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("graph", &PhGraphReferenceNode::asset,
                &PhGraphReferenceNode::setAsset)
      .meta("options_method", "graphChoices")
      .meta(PhMeta::Description,
            "The graph this node is. A Continuous one steps with this graph; "
            "one that runs per event is run by `start`.")
      .readonly_property("status", &PhGraphReferenceNode::status)
      .meta(PhMeta::Description, "Whether the graph is there, and whole.");
}
