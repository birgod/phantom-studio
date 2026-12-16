#include "scene/graph/PhGraphExecutor.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/PhSignalChainBuilder.hpp"
#include "scene/graph/run/PhGraphRunRecord.hpp"

#include <algorithm>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

struct PhGraphPlan {
  std::unordered_map<PhGraphNode *, std::vector<PhGraphNode *>> dataDownstream;
  std::unordered_map<PhGraphPort *, PhGraphPort *> dataFeeders;
  std::unordered_map<PhGraphPort *, std::vector<PhGraphPort *>> execTargets;
  std::vector<PhGraphNode *> order;
  // The faces of the groups' boundaries that show a value without carrying it,
  // and where it is from: a look at a group, or inside one, reads them.
  std::vector<std::pair<PhGraphPort *, PhGraphPort *>> shown;
};

struct PhGraphExecEvent {
  PhGraphPort *source = nullptr;
  PhGraphPort *target = nullptr;
};

// The group whose contents step with the graph it is in.
PhGroupNode *splicedGroup(PhGraphNode *node) {
  auto *group = dynamic_cast<PhGroupNode *>(node);
  return group && !group->runsApart() ? group : nullptr;
}

void collect(const PhGraphContainer &contents,
             std::vector<PhGraphNode *> &nodes,
             std::vector<PhGraphConnection *> *connections) {
  for (auto *node : contents.getNodes())
    nodes.push_back(node);
  if (connections)
    for (auto *connection : contents.getConnections())
      connections->push_back(connection);
  for (auto *node : contents.getNodes())
    if (auto *group = splicedGroup(node))
      collect(group->container(), nodes, connections);
}

PhGraphPlan buildPlan(const PhGraphContainer &contents,
                      const PhGroupNode *face) {
  PhGraphPlan plan;

  std::vector<PhGraphNode *> allNodes;
  std::vector<PhGraphConnection *> allConnections;
  collect(contents, allNodes, &allConnections);

  // Groups and their anchors are structural, and spliced out; the node the
  // contents are in is run by the graph around it. The anchors of what a For
  // Each has in it, instantiated, are in no group: the ends of their graph.
  const auto isExecutable = [face](PhGraphNode *node) {
    return node && node != face && !splicedGroup(node) &&
           !(node->getParent() && dynamic_cast<PhGraphInterfaceNode *>(node));
  };

  // Group boundaries. dataBridge maps a producer-face output port to the input
  // port whose incoming feed it mirrors (walked backward to a real producer).
  // execForward maps a boundary exec input to the exec output it re-emerges at
  // (walked forward to real exec inputs).
  std::unordered_map<PhGraphPort *, PhGraphPort *> dataBridge;
  std::unordered_map<PhGraphPort *, PhGraphPort *> execForward;
  std::unordered_map<PhGraphPort *, PhVariant> fallbacks;
  const auto bridge = [&](const PhGroupNode &group) {
    for (const auto &slot : group.interfaceSlots()) {
      PhGraphPort *ext = group.findPort(slot.externalPortId);
      PhGraphPort *proxy = group.proxyPort(slot);
      if (!ext || !proxy)
        continue;
      if (slot.direction == PhGraphPortDirection::Input) {
        dataBridge[proxy] = ext; // proxy output re-emits ext input's feed
        execForward[ext] = proxy;
        if (ext->isData())
          fallbacks[proxy] = group.slotFallback(slot);
      } else if (&group != face) {
        dataBridge[ext] = proxy; // ext output re-emits proxy input's feed
        execForward[proxy] = ext;
      }
    }
  };
  if (face)
    bridge(*face);
  for (auto *node : allNodes)
    if (const auto *group = splicedGroup(node))
      bridge(*group);

  std::unordered_map<PhGraphPort *, PhGraphPort *> rawFeeder; // input -> output
  std::unordered_map<PhGraphPort *, std::vector<PhGraphPort *>> rawExecOut;
  for (auto *connection : allConnections) {
    auto *from = connection->fromPort();
    auto *to = connection->toPort();
    if (!from || !to)
      continue;
    if (from->isExec())
      rawExecOut[from].push_back(to);
    else
      rawFeeder[to] = from;
  }

  // Walk a producer-face output backward through group boundaries to the real
  // producer output that ultimately supplies its value.
  auto resolveProducer = [&](PhGraphPort *out) -> PhGraphPort * {
    std::unordered_set<PhGraphPort *> guard;
    while (out) {
      auto bridge = dataBridge.find(out);
      if (bridge == dataBridge.end())
        return out;
      if (!guard.insert(out).second)
        return nullptr;
      auto feed = rawFeeder.find(bridge->second);
      if (feed == rawFeeder.end()) {
        // Unwired: what was set on the pin by hand, else what the graph inside
        // says it is then.
        if (bridge->second->value().isValid())
          return bridge->second;
        if (auto fallback = fallbacks.find(out);
            fallback != fallbacks.end() && fallback->second.isValid()) {
          out->setValue(fallback->second);
          return out;
        }
        return nullptr;
      }
      out = feed->second;
    }
    return nullptr;
  };

  for (const auto &[face, _] : dataBridge)
    if (face->isData())
      if (auto *producer = resolveProducer(face); producer && producer != face)
        plan.shown.emplace_back(face, producer);

  std::unordered_map<PhGraphNode *, int> indegree;
  for (auto *node : allNodes)
    if (isExecutable(node))
      indegree[node] = 0;

  for (auto *node : allNodes) {
    if (!isExecutable(node))
      continue;
    for (auto *input : node->getInputs()) {
      if (!input->isData())
        continue;
      auto feed = rawFeeder.find(input);
      if (feed == rawFeeder.end())
        continue;
      PhGraphPort *producer = resolveProducer(feed->second);
      if (!producer)
        continue;
      plan.dataFeeders[input] = producer;
      auto *src = producer->getNode();
      if (!isExecutable(src) || src == node)
        continue;
      plan.dataDownstream[src].push_back(node);
      ++indegree[node];
    }
  }

  // Expand a raw exec target forward through group boundaries to real inputs.
  auto expandExecTarget = [&](PhGraphPort *target,
                              std::vector<PhGraphPort *> &out) {
    std::vector<PhGraphPort *> stack{target};
    std::unordered_set<PhGraphPort *> guard;
    while (!stack.empty()) {
      auto *cur = stack.back();
      stack.pop_back();
      if (!cur || !guard.insert(cur).second)
        continue;
      auto forward = execForward.find(cur);
      if (forward == execForward.end()) {
        if (isExecutable(cur->getNode()))
          out.push_back(cur);
        continue;
      }
      auto next = rawExecOut.find(forward->second);
      if (next == rawExecOut.end())
        continue;
      for (auto *port : next->second)
        stack.push_back(port);
    }
  };

  for (auto &[execOut, targets] : rawExecOut) {
    if (!isExecutable(execOut->getNode()))
      continue;
    std::vector<PhGraphPort *> resolved;
    for (auto *target : targets)
      expandExecTarget(target, resolved);
    plan.execTargets[execOut] = std::move(resolved);
  }

  std::vector<PhGraphNode *> ready;
  for (auto &[node, degree] : indegree)
    if (degree == 0)
      ready.push_back(node);

  std::unordered_set<PhGraphNode *> processed;
  while (!ready.empty()) {
    auto *node = ready.back();
    ready.pop_back();
    if (!processed.insert(node).second)
      continue;

    plan.order.push_back(node);
    for (auto *next : plan.dataDownstream[node])
      if (--indegree[next] == 0)
        ready.push_back(next);
  }

  for (auto *node : allNodes)
    if (isExecutable(node) && processed.insert(node).second)
      plan.order.push_back(node);

  return plan;
}

} // namespace

struct PhGraphExecutor::Impl {
  PhGraphContainer &contents;
  PhGroupNode *face;

  Impl(PhGraphContainer &of, PhGroupNode *in) : contents(of), face(in) {}

  PhGraphPlan plan() const { return buildPlan(contents, face); }

  // See holdPulses(): the nodes its pulses may come from.
  std::optional<std::unordered_set<const PhGraphNode *>> followed;

  // Last signal topology compiled, so a tick that changed nothing costs one
  // walk rather than a rebuild. 0 means nothing has been compiled yet.
  uint64_t signalSignature = 0;
  bool signalCompiled = false;
  std::string signalError;

  // See textFor(), by the output's id.
  std::unordered_map<std::string, std::pair<std::shared_ptr<void>, PhVariant>>
      texts;

  std::unordered_map<std::string, uint64_t> inputRevisions;
  std::unordered_map<std::string, uint64_t> execOutputRevisions;
  std::deque<PhGraphExecEvent> execQueue;
  std::deque<PhGraphExecEvent> nextExecQueue;
  PhGraphExecutionLimits limits;

  // How deep in a step the executor is: nodes are being run, so a pulse put on
  // an exec output now is picked up as they finish rather than sent at once.
  int depth = 0;
  // Nodes that pulsed an output from outside their own process() while a step
  // ran (a script calling another node's trigger()).
  std::vector<PhGraphNode *> pulsed;
  // The run this steps, when the graph is one event's instance.
  std::shared_ptr<PhGraphRun> run;
  // The step's start moment, when something has asked for it.
  std::optional<double> moment;

  struct Step {
    Impl &impl;
    explicit Step(Impl &i) : impl(i) {
      if (impl.depth++ == 0)
        impl.moment.reset();
    }
    ~Step() { --impl.depth; }
  };

  void process(PhGraphNode &node) {
    PhGraphRunRecord *record = run ? run->record.get() : nullptr;
    if (!record) {
      node.process();
      return;
    }
    const auto began = PhGraphRunRecord::Clock::now();
    node.process();
    record->ran(node, began, PhGraphRunRecord::Clock::now());
  }

  // Send on what pulsed nodes put on their outputs, and what that runs.
  void drainWithPulses(const PhGraphPlan &plan,
                       std::unordered_set<PhGraphNode *> &ranNodes) {
    drainExecQueue(plan, ranNodes);
    while (!pulsed.empty()) {
      for (auto *node : std::exchange(pulsed, {}))
        enqueueExecOutputs(*node, plan, ranNodes);
      drainExecQueue(plan, ranNodes);
    }
  }

  static void showValues(const PhGraphPlan &plan) {
    for (const auto &[face, producer] : plan.shown)
      face->setValue(producer->value());
  }

  // What an output gives a text pin: a list or an object as its JSON, written
  // out once for as long as it is the same one.
  PhVariant textFor(const PhGraphPort &output) {
    const PhVariant &value = output.value();
    if (!phIsStructured(value))
      return value;
    auto &text = texts[output.getId()];
    if (text.first != value.getObjectRef())
      text = {value.getObjectRef(), PhVariant(phValueText(value))};
    return text.second;
  }

  // Brings the values `node` is about to read up to date: what works out an
  // output from its inputs runs again where those have changed since. A pulse
  // runs a node in the middle of a step, after the nodes between it and the
  // last one a pulse ran have had their turn.
  void refreshFeeders(PhGraphNode &node, const PhGraphPlan &plan,
                      std::unordered_set<PhGraphNode *> &seen) {
    for (auto *input : node.getInputs()) {
      const auto feeder = plan.dataFeeders.find(input);
      auto *source = feeder != plan.dataFeeders.end() && feeder->second
                         ? feeder->second->getNode()
                         : nullptr;
      if (!source ||
          source->executionPolicy() != PhGraphExecutionPolicy::OnInputChanged ||
          !seen.insert(source).second)
        continue;
      refreshFeeders(*source, plan, seen);
      pullDataInputs(*source, plan);
      if (consumeInputChanges(*source, PhGraphPortKind::Data)) {
        process(*source);
        snapshotInputs(*source);
      }
    }
  }

  void pullDataInputs(PhGraphNode &node, const PhGraphPlan &plan) {
    for (auto *input : node.getInputs()) {
      if (!input->isData())
        continue;
      if (auto it = plan.dataFeeders.find(input);
          it != plan.dataFeeders.end() && it->second)
        input->setValue(input->dataType() == "string" ? textFor(*it->second)
                                                      : it->second->value());
    }
    // A property driven by a pin is current before the node reads it, however
    // it runs -- a model node is never run, only read.
    node.applyPropertyPins();
  }

  bool consumeInputChanges(PhGraphNode &node, PhGraphPortKind kind) {
    bool changed = false;
    const std::string propertyKey = node.getId() + ":properties";
    const uint64_t propertyRevision = node.getPropertyRevision();
    auto [propertyIt, propertyInserted] =
        inputRevisions.emplace(propertyKey, propertyRevision);
    if (propertyInserted) {
      changed = true;
    } else if (propertyIt->second != propertyRevision) {
      changed = true;
      propertyIt->second = propertyRevision;
    }

    for (auto *input : node.getInputs()) {
      if (input->kind() != kind)
        continue;

      const uint64_t revision = input->revision();
      auto [it, inserted] = inputRevisions.emplace(input->getId(), revision);
      if (inserted) {
        changed = true;
      } else if (it->second != revision) {
        changed = true;
        it->second = revision;
      }
    }
    return changed;
  }

  void snapshotInputs(PhGraphNode &node) {
    for (auto *input : node.getInputs())
      inputRevisions[input->getId()] = input->revision();
  }

  void pushExecEvent(std::deque<PhGraphExecEvent> &queue,
                     PhGraphExecEvent event) {
    // One wire's pulses run together when its target has not run yet; another
    // wire's is its own.
    for (const auto &queued : queue)
      if (queued.target == event.target && queued.source == event.source)
        return;
    queue.push_back(std::move(event));
  }

  void enqueueExecOutputs(PhGraphNode &node, const PhGraphPlan &plan,
                          const std::unordered_set<PhGraphNode *> &ranNodes) {
    for (auto *output : node.getOutputs()) {
      if (!output->isExec())
        continue;

      const uint64_t revision = output->revision();
      auto [revisionIt, inserted] =
          execOutputRevisions.emplace(output->getId(), revision);
      if (inserted) {
        if (revision == 0)
          continue;
      } else if (revisionIt->second == revision) {
        continue;
      } else {
        revisionIt->second = revision;
      }

      if (followed && !followed->contains(&node))
        continue;

      auto targetsIt = plan.execTargets.find(output);
      if (targetsIt == plan.execTargets.end() || targetsIt->second.empty()) {
        if (run && output->getName() == "failed")
          run->fail(node, node.failureMessage());
        continue;
      }

      for (auto *target : targetsIt->second) {
        auto *targetNode = target ? target->getNode() : nullptr;
        if (followed && targetNode)
          followed->insert(targetNode);
        PhGraphExecEvent event{output, target};
        if (!targetNode || ranNodes.find(targetNode) != ranNodes.end())
          pushExecEvent(nextExecQueue, std::move(event));
        else
          pushExecEvent(execQueue, std::move(event));
      }
    }
  }

  // Hand a node the pulses already queued for it, one to a pin, before its
  // frame's run. True if there were any.
  bool takeQueuedPulses(PhGraphNode &node) {
    std::unordered_set<PhGraphPort *> took;
    for (auto it = execQueue.begin(); it != execQueue.end();) {
      if (it->target && it->target->getNode() == &node &&
          took.insert(it->target).second) {
        it->target->receivePulse();
        it = execQueue.erase(it);
      } else {
        ++it;
      }
    }
    return !took.empty();
  }

  void carryDeferredExecEvents() {
    while (!nextExecQueue.empty()) {
      auto event = std::move(nextExecQueue.front());
      nextExecQueue.pop_front();
      pushExecEvent(execQueue, std::move(event));
    }
  }

  void drainExecQueue(const PhGraphPlan &plan,
                      std::unordered_set<PhGraphNode *> &ranNodes) {
    size_t processed = 0;
    while (!execQueue.empty() && processed < limits.maxExecEventsPerTick &&
           !(run && run->failed())) {
      auto event = std::move(execQueue.front());
      execQueue.pop_front();

      auto *target = event.target;
      auto *targetNode = target ? target->getNode() : nullptr;
      if (!targetNode)
        continue;

      if (ranNodes.find(targetNode) != ranNodes.end()) {
        pushExecEvent(nextExecQueue, std::move(event));
        continue;
      }

      target->receivePulse();
      std::unordered_set<PhGraphNode *> seen;
      refreshFeeders(*targetNode, plan, seen);
      pullDataInputs(*targetNode, plan);
      process(*targetNode);
      snapshotInputs(*targetNode);
      ranNodes.insert(targetNode);
      enqueueExecOutputs(*targetNode, plan, ranNodes);
      ++processed;
    }

    while (!execQueue.empty()) {
      auto event = std::move(execQueue.front());
      execQueue.pop_front();
      pushExecEvent(nextExecQueue, std::move(event));
    }
  }
};

std::vector<PhGraphNode *>
phNodesSteppedWith(const PhGraphContainer &contents) {
  std::vector<PhGraphNode *> nodes;
  collect(contents, nodes, nullptr);
  return nodes;
}

PhGraphExecutor::PhGraphExecutor(PhGraphContainer &contents, PhGroupNode *face)
    : _impl(std::make_unique<Impl>(contents, face)) {}
PhGraphExecutor::~PhGraphExecutor() = default;

void PhGraphExecutor::processAll() {
  Impl::Step step(*_impl);
  const PhGraphPlan plan = _impl->plan();
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  for (auto *node : plan.order) {
    _impl->pullDataInputs(*node, plan);
    _impl->process(*node);
    _impl->snapshotInputs(*node);
    ranNodes.insert(node);
    _impl->enqueueExecOutputs(*node, plan, ranNodes);
  }
  _impl->drainWithPulses(plan, ranNodes);
  Impl::showValues(plan);
}

void PhGraphExecutor::processNode(PhGraphNode *node) {
  if (!node)
    return;
  Impl::Step step(*_impl);
  const PhGraphPlan plan = _impl->plan();
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  _impl->pullDataInputs(*node, plan);
  _impl->process(*node);
  _impl->snapshotInputs(*node);
  ranNodes.insert(node);
  _impl->enqueueExecOutputs(*node, plan, ranNodes);
  _impl->drainWithPulses(plan, ranNodes);
  Impl::showValues(plan);
}

void PhGraphExecutor::readInputs(PhGraphNode &node) {
  Impl::Step step(*_impl);
  const PhGraphPlan plan = _impl->plan();
  std::unordered_set<PhGraphNode *> seen;
  _impl->refreshFeeders(node, plan, seen);
  _impl->pullDataInputs(node, plan);
}

// Rebuild and publish the DSP chain when the signal topology changed.
//
// Driven by walking rather than by a dirty flag someone has to remember to
// set: a missed flag leaves the audio thread running the previous patch, and
// nothing about the sound says which edit failed to arrive.
void PhGraphExecutor::syncSignalChain() {
  auto *server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  if (!server)
    return;

  const PhGraphContainer &container = _impl->contents;
  const uint64_t signature = phSignalChainSignature(container);
  if (_impl->signalCompiled && signature == _impl->signalSignature)
    return;

  PhAudioProcessSetup setup;
  setup.sampleRate = server->format().sampleRate;
  setup.inputChannels = server->format().channels;
  setup.outputChannels = server->format().channels;

  PhSignalChainBuild build = phBuildSignalChain(container, setup);
  _impl->signalSignature = signature;
  _impl->signalCompiled = true;

  if (!build.error.empty()) {
    // Said once per topology, not once per frame: the graph is edited by hand
    // and spends most of its time halfway to somewhere.
    if (build.error != _impl->signalError)
      PH_LOG_WARN("Signal chain not built: {}", build.error);
    _impl->signalError = build.error;
    server->setChain(nullptr);
    return;
  }
  _impl->signalError.clear();
  server->setChain(std::move(build.chain));
}

void PhGraphExecutor::update(const PhGraphFrameContext &context) {
  (void)context;
  Impl::Step step(*_impl);
  if (!_impl->run)
    syncSignalChain();
  const PhGraphPlan plan = _impl->plan();
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  for (auto *node : plan.order) {
    _impl->pullDataInputs(*node, plan);

    bool shouldProcess = false;
    switch (node->executionPolicy()) {
    case PhGraphExecutionPolicy::EveryFrame:
      shouldProcess = true;
      _impl->snapshotInputs(*node);
      break;
    case PhGraphExecutionPolicy::OnInputChanged:
      shouldProcess = _impl->consumeInputChanges(*node, PhGraphPortKind::Data);
      break;
    case PhGraphExecutionPolicy::OnExecute:
      shouldProcess = false;
      break;
    case PhGraphExecutionPolicy::Manual:
      _impl->snapshotInputs(*node);
      break;
    }

    if (!shouldProcess && node->needsGraphTick())
      shouldProcess = true;

    if (shouldProcess) {
      // A node that runs every frame has to be handed its pulses here, or by
      // the drain after it: the drain sends a pulse for a node that already ran
      // on to the next step, where the node runs first again, so the pulse
      // would never land. Only a run that took a pulse counts as having run --
      // one pulse reaches every node it is wired to in its own step, whichever
      // order they run in, so players it starts share one start moment.
      //
      // A node run only because it is busy (needsGraphTick) keeps its pulses
      // waiting until it is not: that wait is what its trigger policy reads.
      const bool everyFrame =
          node->executionPolicy() == PhGraphExecutionPolicy::EveryFrame;
      const bool pulsed = everyFrame && _impl->takeQueuedPulses(*node);
      _impl->process(*node);
      _impl->snapshotInputs(*node);
      if (pulsed || !everyFrame)
        ranNodes.insert(node);
      _impl->enqueueExecOutputs(*node, plan, ranNodes);
    }
  }
  _impl->drainWithPulses(plan, ranNodes);
  Impl::showValues(plan);
}

void PhGraphExecutor::forgetPulses(const PhGraphPort *port) {
  const auto of = [&](const PhGraphExecEvent &event) {
    return event.source == port || event.target == port;
  };
  std::erase_if(_impl->execQueue, of);
  std::erase_if(_impl->nextExecQueue, of);
  std::erase(_impl->pulsed, port->getNode());
  if (_impl->followed)
    _impl->followed->erase(port->getNode());
}

bool PhGraphExecutor::isStepping() const { return _impl->depth > 0; }

void PhGraphExecutor::notePulses(PhGraphNode &node) {
  if (std::ranges::find(_impl->pulsed, &node) == _impl->pulsed.end())
    _impl->pulsed.push_back(&node);
}

void PhGraphExecutor::routePulses(PhGraphNode &node) {
  if (_impl->depth > 0) {
    notePulses(node);
    return;
  }
  Impl::Step step(*_impl);
  const PhGraphPlan plan = _impl->plan();
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  _impl->enqueueExecOutputs(node, plan, ranNodes);
  _impl->drainWithPulses(plan, ranNodes);
}

double PhGraphExecutor::startMoment() {
  if (!_impl->moment) {
    auto *audio = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    _impl->moment = audio ? audio->mixTime() + kStartLead : -1.0;
  }
  return *_impl->moment;
}

PhGraphExecutionLimits PhGraphExecutor::executionLimits() const {
  return _impl->limits;
}

void PhGraphExecutor::setExecutionLimits(const PhGraphExecutionLimits &limits) {
  _impl->limits = limits;
}

void PhGraphExecutor::setRun(std::shared_ptr<PhGraphRun> run) {
  _impl->run = std::move(run);
}

bool PhGraphExecutor::hasPulses() const {
  return !_impl->execQueue.empty() || !_impl->nextExecQueue.empty() ||
         !_impl->pulsed.empty();
}

void PhGraphExecutor::holdPulses() {
  _impl->execQueue.clear();
  _impl->nextExecQueue.clear();
  _impl->pulsed.clear();
  _impl->followed.emplace();
}

void PhGraphExecutor::follow(PhGraphNode &node) {
  if (_impl->followed)
    _impl->followed->insert(&node);
}

bool PhGraphExecutor::isQuiet() const {
  return !hasPulses() &&
         (!_impl->followed ||
          std::ranges::none_of(*_impl->followed, [](const auto *node) {
            return node->needsGraphTick();
          }));
}

void PhGraphExecutor::reset() {
  _impl->followed.reset();
  _impl->pulsed.clear();
  _impl->texts.clear();
  _impl->inputRevisions.clear();
  _impl->execOutputRevisions.clear();
  _impl->execQueue.clear();
  _impl->nextExecQueue.clear();
  // Pulses given before are over: started again, the nodes would pass on
  // their last ones.
  for (auto *node : phNodesSteppedWith(_impl->contents))
    for (const auto *output : node->getOutputs())
      if (output->isExec())
        _impl->execOutputRevisions[output->getId()] = output->revision();
}

void PhGraphExecutor::startOver() {
  // A node counting its pulses from 0 again would not fire on a count its
  // output still has.
  for (auto *node : phNodesSteppedWith(_impl->contents))
    for (auto *output : node->getOutputs())
      if (output->isExec())
        output->forgetPulses();
  reset();
}
