#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneIdRemap.hpp"
#include "scene/graph/PhGraphArchive.hpp"
#include "scene/graph/PhGraphExecutor.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/nodes/graph/PhGraphCallNode.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/run/PhGraphLibrary.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"
#include "scene/graph/run/PhGraphTask.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {

constexpr const char *kDefaultName = "Graph";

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
  // Its contents run as a Task.
  bool apart = false;
};

PhGraphReferenceNode::PhGraphReferenceNode()
    : PhGraphTaskNode(kDefaultName), _impl(std::make_unique<Impl>()) {
  clearContents();
}

PhGraphReferenceNode::~PhGraphReferenceNode() = default;

const std::string &PhGraphReferenceNode::asset() const { return _impl->asset; }

void PhGraphReferenceNode::setAsset(const std::string &graph) {
  // By its id, which stays when the file is moved or renamed.
  auto *graphs = graph.empty() ? nullptr : library();
  const std::string known = graphs ? graphs->find(graph)->assetId : "";
  const std::string &id = known.empty() ? graph : known;
  if (_impl->asset == id)
    return;
  const std::string former = std::exchange(_impl->asset, id);
  _impl->built = false;
  // Out of a graph it is being read from a file, which says its name.
  if (auto *known = getGraph() ? library() : nullptr)
    setName(known->nameFor(getName(), kDefaultName, former, id));
  if (getGraph())
    getGraph()->refreshParts();
  notifyPropertyChanged("graph");
}

const std::shared_ptr<const PhGraphDefinition> &
PhGraphReferenceNode::definition() const {
  return _impl->definition;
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
  // One going on goes by what it started with.
  if (!getGraph() || !graphs || isGoing())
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
  const PhGraphExecution execution = _impl->definition->execution;
  _impl->absent =
      syncTaskPins(phRunInputs(execution), phRunOutputs(execution), absent);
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
  _impl->apart = false;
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

  _impl->apart = definition.execution == PhGraphExecution::Task;
  setExecutionPolicy(_impl->apart ? PhGraphExecutionPolicy::EveryFrame
                                  : PhGraphExecutionPolicy::OnInputChanged);
  syncPins(PhAbsentPin::Keep);
  makeContents();
  contentsAreNew();
  notifyPropertyChanged("status");
}

void PhGraphReferenceNode::makeContents() {
  const PhGraphDefinition &definition = *_impl->definition;
  const PhGraphSignature &signature = definition.signature;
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

  if (definition.execution == PhGraphExecution::PerEvent) {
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
    // What is wrong in a part of it is wrong with it.
    for (const auto *node : std::as_const(*this).container().getNodes())
      if (const auto *part = dynamic_cast<const PhGraphReferenceNode *>(node);
          part && _impl->error.empty() && !part->_impl->error.empty())
        _impl->error = part->getName() + ": " + part->_impl->error;
    bindFaces();
  }
}

// ------------------------------------------------------------------ Tasks

bool PhGraphReferenceNode::runsApart() const {
  // Asked while it is being made, by what it is made of.
  return _impl && _impl->apart;
}

const PhGraphSignature &PhGraphReferenceNode::signature() const {
  static const PhGraphSignature kNone;
  return _impl->definition ? _impl->definition->signature : kNone;
}

void PhGraphReferenceNode::pulse(const std::string &input) {
  auto *port = findInput(input);
  if (runsApart()) {
    PhGraphTaskNode::pulse(input);
    return;
  }
  if (!port || !port->isExec() || !isStarted())
    return;
  // Nothing of what it is listens to its own pins: a wire is led through them.
  if (auto *graph = inputNode()) {
    graph->trigger(input);
    return;
  }
  for (auto *node : container().getNodes())
    if (auto *call = dynamic_cast<PhGraphCallNode *>(node)) {
      call->findInput(input)->receivePulse();
      getGraph()->processNode(call);
    }
}

uint64_t PhGraphReferenceNode::pulses(const std::string &output) const {
  const PhGraphPort *port = nullptr;
  if (runsApart())
    port = findOutput(output);
  else
    for (const auto *node : container().getNodes())
      if (!port)
        port = dynamic_cast<const PhGraphCallNode *>(node)
                   ? node->findOutput(output)
               : dynamic_cast<const PhGraphOutputNode *>(node)
                   ? node->findInput(output)
                   : nullptr;
  return port && port->isExec() ? port->revision() : 0;
}

void PhGraphReferenceNode::process() {
  if (runsApart())
    processTask();
}

void PhGraphReferenceNode::renew() {
  clearSlots();
  auto former = takeContents();
  makeContents();
  letGo(std::move(former));
}

// What was saved or chosen meanwhile.
void PhGraphReferenceNode::ended() {
  if (auto *graphs = library();
      graphs && getGraph() &&
      (!_impl->built || graphs->stampOf(_impl->asset) != _impl->stamp))
    getGraph()->refreshParts();
}

const PhGraphParameter *
PhGraphReferenceNode::input(const std::string &name) const {
  return _impl->definition ? _impl->definition->signature.input(name) : nullptr;
}

PH_REGISTRATION {
  PhType<PhGraphReferenceNode>("GraphReferenceNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphTaskNode>()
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
            "The graph this node is. A Continuous one steps with this graph; a "
            "Task, and one that runs per event, is run by `start`.")
      .readonly_property("status", &PhGraphReferenceNode::status)
      .meta(PhMeta::Description, "Whether the graph is there, and whole.");
}
