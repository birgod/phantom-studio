#include "graph/PhStartableNode.hpp"

#include "graph/PhGraphExecutor.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "graph/run/PhGraphSession.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <thread>
#include <unordered_map>
#include <utility>

struct PhStartableNode::Impl {
  PhGraphExecutor executor;
  PhGraphSession session;
  // Its nodes have been through a start.
  bool used = false;
  // Time its nodes have yet to step.
  double due = 0.0;
  double time = 0.0;
  uint64_t frame = 0; // of this start
  uint64_t steps = 0; // of all of them
  // To be started again once over.
  bool again = false;
  std::string failure;
  // The pulses seen, by pin: its own, and its Graph Outputs'.
  using Pulses = std::unordered_map<std::string, uint64_t>;
  Pulses taken;
  Pulses given;
  // Of its own contents: what they declare, and the pins nothing does any
  // more, kept for their wires.
  PhGraphSignature declared;
  std::vector<std::string> absent;

  explicit Impl(PhStartableNode &node)
      : executor(node.container(), &node), session(node.container(), executor) {
  }

  static bool isNew(const PhGraphPort &port, Pulses &pulses) {
    uint64_t &seen = pulses[port.getId()];
    return std::exchange(seen, port.revision()) != port.revision();
  }
};

PhStartableNode::PhStartableNode(const std::string &name)
    : PhContainerNode(name), _impl(std::make_unique<Impl>(*this)) {}

PhStartableNode::~PhStartableNode() = default;

PhStartableNode *PhStartableNode::startableAround(const PhGraphNode &node) {
  return dynamic_cast<PhStartableNode *>(apartAround(node));
}

bool PhStartableNode::isGoing() const { return _impl->session.isGoing(); }
bool PhStartableNode::isStopping() const { return _impl->session.isStopping(); }

std::shared_ptr<PhGraphRun> PhStartableNode::sessionRun() const {
  return _impl->session.run();
}

PhGraphExecutor &PhStartableNode::executor() { return _impl->executor; }

std::vector<std::string_view> PhStartableNode::runInputs() const {
  return phRunInputs(PhGraphMode::Started);
}

std::vector<std::string_view> PhStartableNode::runOutputs() const {
  return phRunOutputs(PhGraphMode::Started);
}

void PhStartableNode::makeOwnContents() {
  clearContents();
  auto input = std::make_shared<PhGraphInputNode>();
  input->setPosition({-320.0f, 0.0f});
  addNode(std::move(input));
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setPosition({320.0f, 0.0f});
  addNode(std::move(output));
}

void PhStartableNode::declareOwnContents(PhAbsentPin absent) {
  PhGraphSignature &signature = _impl->declared;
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
  _impl->absent = syncStartPins(runInputs(), runOutputs(), absent);
  bindFaces();
}

const PhGraphSignature &PhStartableNode::ownSignature() const {
  return _impl->declared;
}

PhDiagnostic PhStartableNode::ownContentsStatus(bool apart) const {
  if (apart && !inputNode())
    return PhDiagnostic::error(
        "It has no Graph Input to start from: put one in it.");
  if (const std::string why = apart ? phWhyNotRun(container(), true) : "";
      !why.empty())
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

uint64_t PhStartableNode::steps() const { return _impl->steps; }
void PhStartableNode::contentsAreNew() { _impl->used = false; }

std::string PhStartableNode::failureMessage() const { return _impl->failure; }

PhVariant
PhStartableNode::slotFallback(const PhGraphInterfaceSlot &slot) const {
  const auto *parameter = signature().input(slot.name);
  return parameter ? parameter->fallback : PhVariant();
}

PhGraphInputNode *PhStartableNode::inputNode() const {
  for (auto *node : container().getNodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      return input;
  return nullptr;
}

std::vector<std::string>
PhStartableNode::syncStartPins(const std::vector<std::string_view> &inputs,
                               const std::vector<std::string_view> &outputs,
                               PhAbsentPin absent) {
  for (const auto name : inputs)
    if (!findInput(std::string(name)))
      addExecInput(std::string(name));
  for (const auto name : outputs)
    if (findOutput(std::string(name)))
      continue;
    else if (name == "error" || name == "state")
      addOutput(std::string(name), "string");
    else if (name == "running")
      addOutput("running", "bool");
    else
      addExecOutput(std::string(name));
  auto kept = phSyncParameterPorts(*this, PhGraphPortDirection::Input,
                                   signature().inputs, inputs, absent);
  const auto out = phSyncParameterPorts(*this, PhGraphPortDirection::Output,
                                        signature().outputs, outputs, absent);
  kept.insert(kept.end(), out.begin(), out.end());
  return kept;
}

void PhStartableNode::bindFaces() {
  clearSlots();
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
  if (const auto *input = inputNode())
    for (const auto &parameter : signature().inputs)
      addFace(findInput(parameter.name), input->findOutput(parameter.name));
  for (const auto &parameter : signature().outputs)
    for (const auto *node : container().getNodes())
      if (dynamic_cast<const PhGraphOutputNode *>(node))
        if (auto *inside = node->findInput(parameter.name)) {
          addFace(findOutput(parameter.name), inside);
          break;
        }
}

bool PhStartableNode::takePulse(const std::string &input) {
  const auto *port = findInput(input);
  return port && port->isExec() && Impl::isNew(*port, _impl->taken);
}

void PhStartableNode::onStart() {
  PhContainerNode::onStart();
  // What came in before is over.
  for (const auto *port : getInputs())
    Impl::isNew(*port, _impl->taken);
}

void PhStartableNode::onUpdate(double deltaTime) {
  PhContainerNode::onUpdate(deltaTime);
  _impl->due += deltaTime;
}

void PhStartableNode::processSession() {
  double due = std::exchange(_impl->due, 0.0);
  bool starts = takePulse("start");
  const bool cancels = takePulse("cancel");
  // What it is in may have it wait, or not start at all.
  if (auto *around = dynamic_cast<PhStartableNode *>(getParent());
      starts && around && !around->admits(*this))
    starts = false;
  if (starts && !isGoing()) {
    beginSession();
    due = 0.0;
  } else if (starts && inputNode() &&
             inputNode()->whenRunning() == PhGraphWhenRunning::Restart) {
    _impl->again = true;
    _impl->session.stop(PhGraphRunState::Stopped);
  }
  // Of a start and a cancel at once, the cancel is the safe one to go by.
  if (cancels)
    cancel();
  // Taken whether it listens or not: one left waiting would reach the next
  // start.
  const bool listens = isGoing() && !_impl->session.isStopping();
  for (const auto &parameter : signature().inputs)
    if (parameter.isExec() && takePulse(parameter.name) && listens)
      inputNode()->trigger(parameter.name);
  if (!isGoing())
    return;
  if (due > 0.0 || cancels)
    stepSession(due);
}

void PhStartableNode::cancel() {
  _impl->again = false;
  _impl->session.stop(PhGraphRunState::Stopped);
}

void PhStartableNode::pulse(const std::string &input) {
  auto *port = findInput(input);
  if (!port || !port->isExec() || !isStarted())
    return;
  if (!runsApart()) {
    if (auto *graph = inputNode())
      graph->trigger(input);
    return;
  }
  port->receivePulse();
}

void PhStartableNode::beginSession() {
  _impl->again = false;
  _impl->failure = whyNotStart();
  if (!_impl->failure.empty()) {
    findOutput("error")->setValue(PhVariant(_impl->failure));
    trigger("failed");
    return;
  }
  if (_impl->used)
    renew();
  _impl->used = true;

  auto values = std::make_shared<std::map<std::string, PhVariant>>();
  for (const auto &parameter : signature().inputs)
    if (const auto *port = findInput(parameter.name);
        port && port->isData() && port->value().isValid())
      (*values)[parameter.name] = port->value();
  auto *input = inputNode();
  if (_impl->session.begin(input, PhVariant(values), getName(), run())
          .empty()) {
    _impl->executor.startOver();
    _impl->given.clear();
    _impl->time = 0.0;
    _impl->frame = 0;
    for (auto *node : container().getNodes())
      node->startNode();
    // Once before it starts, so nodes that work out a value have one.
    _impl->executor.update({});
    input->startRun(PhVariant(values));
    stepSession(0.0);
    return;
  }
  showOutputs();
  _impl->failure = _impl->session.info().error;
  findOutput("error")->setValue(PhVariant(_impl->failure));
  trigger("failed");
}

void PhStartableNode::stepSession(double deltaTime) {
  for (auto *node : container().getNodes())
    node->updateNode(deltaTime);
  _impl->time += deltaTime;
  _impl->executor.update({deltaTime, _impl->time, _impl->frame++});
  ++_impl->steps;
  stepped();
  const bool over = _impl->session.settle(deltaTime);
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
    node->stopNode();
  if (_impl->again) {
    beginSession();
    return;
  }
  const PhGraphRunInfo &info = _impl->session.info();
  if (info.state == PhGraphRunState::Failed)
    _impl->failure =
        info.nodeName.empty() ? info.error : info.nodeName + ": " + info.error;
  findOutput("error")->setValue(PhVariant(_impl->failure));
  ended();
  trigger(info.state == PhGraphRunState::Succeeded ? "done"
          : info.state == PhGraphRunState::Failed  ? "failed"
                                                   : "cancelled");
}

// What its Graph Outputs have now; once it has given its result, that.
void PhStartableNode::showOutputs() {
  findOutput("running")->setValue(PhVariant(isGoing()));
  findOutput("error")->setValue(PhVariant(_impl->failure));
  const auto outputs =
      _impl->session.outputs().getAs<std::map<std::string, PhVariant>>();
  for (const auto &parameter : signature().outputs)
    if (auto *port = findOutput(parameter.name); port && port->isData()) {
      const auto value = outputs->find(parameter.name);
      port->setValue(value != outputs->end() ? value->second : PhVariant());
    }
}

// Its graph lets what is started in it clean up before it stops (PhGraph);
// this is for
// a node taken out of one that goes on.
void PhStartableNode::onStop() {
  if (isGoing()) {
    cancel();
    auto last = std::chrono::steady_clock::now();
    for (stepSession(0.0); isGoing();) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      const auto now = std::chrono::steady_clock::now();
      stepSession(std::chrono::duration<double>(now - last).count());
      last = now;
    }
  }
  for (auto *node : container().getNodes())
    node->stopNode();
  if (auto *running = findOutput("running"))
    running->setValue(PhVariant(false));
  PhContainerNode::onStop();
}

PH_REGISTRATION {
  PhType<PhStartableNode>("StartableNode")
      .module("Graph")
      .base_class<PhContainerNode>()
      .method("cancel", &PhStartableNode::cancel)
      .meta(PhMeta::Description,
            "End it while it goes on, once it has cleaned up.")
      .method("pulse", &PhStartableNode::pulse)
      .params({"input"})
      .meta(PhMeta::Description,
            "Fire an input that is a pulse, as a wire would: `start`, "
            "`cancel`, or one it declares (a State Machine's `stop`).");
}
