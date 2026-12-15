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

  // --- A Task's ---
  PhGraphExecutor executor;
  PhGraphTask task;
  bool apart = false;
  // Its nodes have been through a start.
  bool used = false;
  // Time its nodes have yet to step.
  double due = 0.0;
  double time = 0.0;
  uint64_t steps = 0;
  // To be started again once over.
  bool again = false;
  std::string failure;
  // The pulses seen, by pin: its own, and its Graph Outputs'.
  using Pulses = std::unordered_map<std::string, uint64_t>;
  Pulses taken;
  Pulses given;

  explicit Impl(PhGraphReferenceNode &node)
      : executor(node.container(), &node), task(node.container(), executor) {}

  static bool isNew(const PhGraphPort &port, Pulses &pulses) {
    uint64_t &seen = pulses[port.getId()];
    return std::exchange(seen, port.revision()) != port.revision();
  }
};

PhGraphReferenceNode::PhGraphReferenceNode()
    : PhGroupNode(kDefaultName), _impl(std::make_unique<Impl>(*this)) {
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
  const PhGraphDefinition &definition = *_impl->definition;
  const auto inputs = phRunInputs(definition.execution);
  for (const auto name : inputs)
    if (!findInput(std::string(name)))
      addExecInput(std::string(name));
  const auto results = phRunOutputs(definition.execution);
  for (const auto name : results)
    if (findOutput(std::string(name)))
      continue;
    else if (name == "error")
      addOutput("error", "string");
    else if (name == "running")
      addOutput("running", "bool");
    else
      addExecOutput(std::string(name));
  _impl->absent =
      phSyncParameterPorts(*this, PhGraphPortDirection::Input,
                           definition.signature.inputs, inputs, absent);
  const auto outputs =
      phSyncParameterPorts(*this, PhGraphPortDirection::Output,
                           definition.signature.outputs, results, absent);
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
  _impl->used = false;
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
}

// ------------------------------------------------------------------ Tasks

PhGraphReferenceNode *
PhGraphReferenceNode::taskAround(const PhGraphNode &node) {
  for (PhGroupNode *group = node.getParent(); group; group = group->getParent())
    if (group->runsApart())
      return dynamic_cast<PhGraphReferenceNode *>(group);
  return nullptr;
}

bool PhGraphReferenceNode::runsApart() const {
  // Asked while it is being made, by what it is made of.
  return _impl && _impl->apart;
}

bool PhGraphReferenceNode::isGoing() const { return _impl->task.isGoing(); }

std::shared_ptr<PhGraphRun> PhGraphReferenceNode::taskRun() const {
  return _impl->task.run();
}

PhGraphExecutor &PhGraphReferenceNode::executor() { return _impl->executor; }

std::string PhGraphReferenceNode::failureMessage() const {
  return _impl->failure;
}

PhGraphInputNode *PhGraphReferenceNode::inputNode() const {
  for (auto *node : container().getNodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      return input;
  return nullptr;
}

bool PhGraphReferenceNode::takePulse(const std::string &input) {
  const auto *port = findInput(input);
  return port && port->isExec() && Impl::isNew(*port, _impl->taken);
}

void PhGraphReferenceNode::pulse(const std::string &input) {
  auto *port = findInput(input);
  if (!port || !port->isExec() || !isStarted())
    return;
  if (runsApart()) {
    port->receivePulse();
    return;
  }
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

void PhGraphReferenceNode::onStart() {
  PhGroupNode::onStart();
  // What came in before is over.
  for (const auto *port : getInputs())
    Impl::isNew(*port, _impl->taken);
}

void PhGraphReferenceNode::onUpdate(double deltaTime) {
  PhGroupNode::onUpdate(deltaTime);
  _impl->due += deltaTime;
}

// Run every step, and again in the same one for a pulse that comes later in it.
void PhGraphReferenceNode::process() {
  if (!runsApart())
    return;
  double due = std::exchange(_impl->due, 0.0);
  const bool starts = takePulse("start");
  const bool cancels = takePulse("cancel");
  if (starts && !isGoing()) {
    startTask();
    due = 0.0;
  } else if (starts &&
             inputNode()->whenRunning() == PhGraphWhenRunning::Restart) {
    _impl->again = true;
    _impl->task.stop(PhGraphRunState::Stopped);
  }
  // Of a start and a cancel at once, the cancel is the safe one to go by.
  if (cancels)
    cancel();
  // Taken whether it listens or not: one left waiting would reach the next
  // start.
  const bool listens = isGoing() && !_impl->task.isStopping();
  for (const auto &parameter : _impl->definition->signature.inputs)
    if (parameter.isExec() && takePulse(parameter.name) && listens)
      inputNode()->trigger(parameter.name);
  if (!isGoing())
    return;
  if (due > 0.0 || cancels)
    stepTask(due);
}

void PhGraphReferenceNode::cancel() {
  _impl->again = false;
  _impl->task.stop(PhGraphRunState::Stopped);
}

void PhGraphReferenceNode::startTask() {
  _impl->again = false;
  _impl->failure.clear();
  if (_impl->used) {
    clearSlots();
    auto former = takeContents();
    makeContents();
    letGo(std::move(former));
  }
  _impl->used = true;

  auto values = std::make_shared<std::map<std::string, PhVariant>>();
  for (const auto &parameter : _impl->definition->signature.inputs)
    if (const auto *port = findInput(parameter.name);
        port && port->isData() && port->value().isValid())
      (*values)[parameter.name] = port->value();
  auto *input = inputNode();
  if (_impl->task.begin(input, PhVariant(values), getName(), run()).empty()) {
    _impl->executor.reset();
    _impl->given.clear();
    _impl->time = 0.0;
    _impl->steps = 0;
    for (auto *node : container().getNodes())
      node->sceneStart();
    // Once before it starts, so nodes that work out a value have one.
    _impl->executor.update({});
    input->startRun(PhVariant(values));
    stepTask(0.0);
    return;
  }
  showOutputs();
  _impl->failure = _impl->task.info().error;
  findOutput("error")->setValue(PhVariant(_impl->failure));
  trigger("failed");
}

void PhGraphReferenceNode::stepTask(double deltaTime) {
  for (auto *node : container().getNodes())
    node->sceneUpdate(deltaTime);
  _impl->time += deltaTime;
  _impl->executor.update({deltaTime, _impl->time, _impl->steps++});
  const bool over = _impl->task.settle(deltaTime);
  showOutputs();
  for (auto *node : container().getNodes())
    if (dynamic_cast<PhGraphOutputNode *>(node))
      for (const auto *port : node->getInputs())
        if (port->isExec() && port->getName() != "finish" &&
            Impl::isNew(*port, _impl->given))
          trigger(port->getName());
  if (!over)
    return;

  for (auto *node : container().getNodes())
    node->sceneStop();
  if (_impl->again) {
    startTask();
    return;
  }
  const PhGraphRunInfo &info = _impl->task.info();
  if (info.state == PhGraphRunState::Failed)
    _impl->failure =
        info.nodeName.empty() ? info.error : info.nodeName + ": " + info.error;
  findOutput("error")->setValue(PhVariant(_impl->failure));
  trigger(info.state == PhGraphRunState::Succeeded ? "done"
          : info.state == PhGraphRunState::Failed  ? "failed"
                                                   : "cancelled");
  // What was saved or chosen meanwhile.
  if (auto *graphs = library();
      graphs && getGraph() &&
      (!_impl->built || graphs->stampOf(_impl->asset) != _impl->stamp))
    getGraph()->refreshParts();
}

// What its Graph Outputs have now; once it has given its result, that.
void PhGraphReferenceNode::showOutputs() {
  findOutput("running")->setValue(PhVariant(isGoing()));
  findOutput("error")->setValue(PhVariant(_impl->failure));
  const auto outputs =
      _impl->task.outputs().getAs<std::map<std::string, PhVariant>>();
  for (const auto &parameter : _impl->definition->signature.outputs)
    if (auto *port = findOutput(parameter.name); port && port->isData()) {
      const auto value = outputs->find(parameter.name);
      port->setValue(value != outputs->end() ? value->second : PhVariant());
    }
}

// Its graph lets its Tasks clean up before it stops (PhGraphScene); this is for
// a node taken out of one that goes on.
void PhGraphReferenceNode::onStop() {
  if (isGoing()) {
    cancel();
    auto last = std::chrono::steady_clock::now();
    for (stepTask(0.0); isGoing();) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      const auto now = std::chrono::steady_clock::now();
      stepTask(std::chrono::duration<double>(now - last).count());
      last = now;
    }
  }
  for (auto *node : container().getNodes())
    node->sceneStop();
  if (auto *running = findOutput("running"))
    running->setValue(PhVariant(false));
  PhGroupNode::onStop();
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
            "The graph this node is. A Continuous one steps with this graph; a "
            "Task, and one that runs per event, is run by `start`.")
      .method("cancel", &PhGraphReferenceNode::cancel)
      .meta(PhMeta::Description,
            "End a Task that is going on, once it has cleaned up.")
      .readonly_property("status", &PhGraphReferenceNode::status)
      .meta(PhMeta::Description, "Whether the graph is there, and whole.");
}
