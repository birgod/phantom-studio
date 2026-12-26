#include "graph/PhGraphExecutor.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioProgram.hpp"
#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhStepProfile.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhSignalChainBuilder.hpp"
#include "graph/nodes/flow/PhWirelessNodes.hpp"
#include "graph/run/PhGraphRunRecord.hpp"
#include "reflection/PhVariant.hpp"

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <queue>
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
PhContainerNode *splicedGroup(PhGraphNode *node) {
  auto *group = dynamic_cast<PhContainerNode *>(node);
  return group && !group->runsApart() ? group : nullptr;
}

void collect(const PhGraphContainer &contents,
             std::vector<PhGraphNode *> &nodes,
             std::vector<PhGraphConnection *> *connections) {
  for (auto *node : contents.nodes())
    nodes.push_back(node);
  if (connections)
    for (auto *connection : contents.connections())
      connections->push_back(connection);
  for (auto *node : contents.nodes())
    if (auto *group = splicedGroup(node))
      collect(group->container(), nodes, connections);
}

PhGraphPlan buildPlan(const PhGraphContainer &contents,
                      const PhContainerNode *face) {
  PhGraphPlan plan;

  std::vector<PhGraphNode *> allNodes;
  std::vector<PhGraphConnection *> allConnections;
  collect(contents, allNodes, &allConnections);

  // Groups and their anchors are structural, and spliced out; the node the
  // contents are in is run by the graph around it. The anchors of what a For
  // Each has in it, instantiated, are in no group: the ends of their graph.
  const auto isExecutable = [face](PhGraphNode *node) {
    return node && node != face && !splicedGroup(node) &&
           !dynamic_cast<PhWirelessNode *>(node) &&
           !(node->parent() && dynamic_cast<PhGraphInterfaceNode *>(node));
  };

  // Group boundaries. dataBridge maps a producer-face output port to the input
  // port whose incoming feed it mirrors (walked backward to a real producer).
  // execForward maps a boundary exec input to the exec outputs it re-emerges at
  // (walked forward to real exec inputs): one on the other side of a group's
  // edge, and as many as there are Receives of a Send.
  std::unordered_map<PhGraphPort *, PhGraphPort *> dataBridge;
  std::unordered_map<PhGraphPort *, std::vector<PhGraphPort *>> execForward;
  std::unordered_map<PhGraphPort *, PhVariant> fallbacks;
  const auto bridge = [&](const PhContainerNode &group) {
    for (const auto &slot : group.interfaceSlots()) {
      PhGraphPort *ext = group.findPort(slot.externalPortId);
      PhGraphPort *proxy = group.proxyPort(slot);
      if (!ext || !proxy)
        continue;
      if (slot.direction == PhGraphPortDirection::Input) {
        dataBridge[proxy] = ext; // proxy output re-emits ext input's feed
        execForward[ext].push_back(proxy);
        if (ext->isData())
          fallbacks[proxy] = group.slotFallback(slot);
      } else if (&group != face) {
        dataBridge[ext] = proxy; // ext output re-emits proxy input's feed
        execForward[proxy].push_back(ext);
      }
    }
  };
  if (face)
    bridge(*face);
  for (auto *node : allNodes)
    if (const auto *group = splicedGroup(node))
      bridge(*group);
  for (const auto &[receive, sends] : phWirelessLinks(allNodes)) {
    if (receive->isSound())
      continue; // the sound's own: PhSignalChainBuilder
    if (receive->pin()->isExec())
      for (const PhWirelessNode *send : sends)
        execForward[send->pin()].push_back(receive->pin());
    else
      dataBridge[receive->pin()] = sends.front()->pin();
  }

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
    for (auto *input : node->inputs()) {
      if (!input->isData())
        continue;
      auto feed = rawFeeder.find(input);
      if (feed == rawFeeder.end())
        continue;
      PhGraphPort *producer = resolveProducer(feed->second);
      if (!producer)
        continue;
      plan.dataFeeders[input] = producer;
      auto *src = producer->node();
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
        if (isExecutable(cur->node()))
          out.push_back(cur);
        continue;
      }
      for (PhGraphPort *emerged : forward->second)
        if (auto next = rawExecOut.find(emerged); next != rawExecOut.end())
          for (auto *port : next->second)
            stack.push_back(port);
    }
  };

  for (auto &[execOut, targets] : rawExecOut) {
    if (!isExecutable(execOut->node()))
      continue;
    std::vector<PhGraphPort *> resolved;
    for (auto *target : targets)
      expandExecTarget(target, resolved);
    plan.execTargets[execOut] = std::move(resolved);
  }

  // Of the nodes that are ready, the first of the graph runs first: two that
  // have nothing to do with each other always run in the order they were made,
  // and not in one that changes from start to start.
  std::unordered_map<PhGraphNode *, size_t> place;
  std::priority_queue<size_t, std::vector<size_t>, std::greater<>> ready;
  for (size_t i = 0; i < allNodes.size(); ++i) {
    place[allNodes[i]] = i;
    if (const auto it = indegree.find(allNodes[i]);
        it != indegree.end() && it->second == 0)
      ready.push(i);
  }

  std::unordered_set<PhGraphNode *> processed;
  while (!ready.empty()) {
    auto *node = allNodes[ready.top()];
    ready.pop();
    if (!processed.insert(node).second)
      continue;

    plan.order.push_back(node);
    for (auto *next : plan.dataDownstream[node])
      if (--indegree[next] == 0)
        ready.push(place[next]);
  }

  for (auto *node : allNodes)
    if (isExecutable(node) && processed.insert(node).second)
      plan.order.push_back(node);

  return plan;
}

} // namespace

struct PhGraphExecutor::Impl {
  PhGraphContainer &contents;
  PhContainerNode *face;

  Impl(PhGraphContainer &of, PhContainerNode *in) : contents(of), face(in) {}
  ~Impl() { silence(); }

  PhGraphPlan plan() const { return buildPlan(contents, face); }

  // See holdPulses(): the nodes its pulses may come from.
  std::optional<std::unordered_set<const PhGraphNode *>> followed;

  // What the patch plays, by the bus it plays it to.
  std::map<std::string, std::shared_ptr<PhAudioProgram>> programs;
  // What the programs were compiled from, so a tick that changed nothing costs
  // one walk rather than a rebuild: the topology, and the shape of the mix.
  struct SignalState {
    uint64_t signature = 0;
    uint64_t mixLayout = 0;
    int sampleRate = 0;
    int channels = 0;
    bool operator==(const SignalState &) const = default;
  };
  std::optional<SignalState> compiled;
  std::string signalError;

  // Takes the patch off the mixer. The next update puts it back.
  void silence() {
    compiled.reset();
    signalError.clear();
    if (programs.empty())
      return;
    if (auto *server = PhEngine::instance().findSubsystem<PhAudioServer>())
      for (const auto &[bus, program] : programs)
        server->removeProgram(program);
    programs.clear();
  }

  // See valueFor(), by the output's id: what was made, by the type it is for.
  struct Written {
    std::shared_ptr<void> of;
    std::map<std::string, PhVariant> as;
  };
  std::unordered_map<std::string, Written> written;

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
    PhStepProfile::Work work(node, PhStepWork::Update);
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

  // What an output gives an input of that type (phValueForPin), made once for
  // as long as it is of the same one: to the input it is then the same, too.
  PhVariant valueFor(const PhGraphPort &output, const std::string &dataType) {
    const PhVariant &value = output.value();
    if (!value.isObjectRef() || dataType == "any" || dataType == "channels")
      return value;
    const auto of = value.objectRef();
    if (const auto known = written.find(output.id());
        known != written.end() && known->second.of == of)
      if (const auto as = known->second.as.find(dataType);
          as != known->second.as.end())
        return as->second;
    PhVariant made = phValueForPin(value, dataType);
    if (made.isObjectRef() && made.objectRef() == of)
      return value;
    Written &kept = written[output.id()];
    if (kept.of != of)
      kept = {of, {}};
    return kept.as[dataType] = std::move(made);
  }

  // Brings the values `node` is about to read up to date: what works out an
  // output from its inputs runs again where those have changed since. A pulse
  // runs a node in the middle of a step, after the nodes between it and the
  // last one a pulse ran have had their turn.
  void refreshFeeders(PhGraphNode &node, const PhGraphPlan &plan,
                      std::unordered_set<PhGraphNode *> &seen) {
    for (auto *input : node.inputs()) {
      const auto feeder = plan.dataFeeders.find(input);
      auto *source = feeder != plan.dataFeeders.end() && feeder->second
                         ? feeder->second->node()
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
    for (auto *input : node.inputs()) {
      if (!input->isData())
        continue;
      if (auto it = plan.dataFeeders.find(input);
          it != plan.dataFeeders.end() && it->second)
        input->setValue(valueFor(*it->second, input->dataType()));
    }
    // A property driven by a pin is current before the node reads it, however
    // it runs -- a model node is never run, only read.
    node.applyPropertyPins();
  }

  bool consumeInputChanges(PhGraphNode &node, PhGraphPortKind kind) {
    bool changed = false;
    const std::string propertyKey = node.id() + ":properties";
    const uint64_t propertyRevision = node.propertyRevision();
    auto [propertyIt, propertyInserted] =
        inputRevisions.emplace(propertyKey, propertyRevision);
    if (propertyInserted) {
      changed = true;
    } else if (propertyIt->second != propertyRevision) {
      changed = true;
      propertyIt->second = propertyRevision;
    }

    for (auto *input : node.inputs()) {
      if (input->kind() != kind)
        continue;

      const uint64_t revision = input->revision();
      auto [it, inserted] = inputRevisions.emplace(input->id(), revision);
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
    for (auto *input : node.inputs())
      inputRevisions[input->id()] = input->revision();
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
    for (auto *output : node.outputs()) {
      if (!output->isExec())
        continue;

      const uint64_t revision = output->revision();
      auto [revisionIt, inserted] =
          execOutputRevisions.emplace(output->id(), revision);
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
        if (run && output->name() == "failed")
          run->fail(node, node.failureMessage());
        continue;
      }

      for (auto *target : targetsIt->second) {
        auto *targetNode = target ? target->node() : nullptr;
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
      if (it->target && it->target->node() == &node &&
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
      auto *targetNode = target ? target->node() : nullptr;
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

PhGraphExecutor::PhGraphExecutor(PhGraphContainer &contents,
                                 PhContainerNode *face)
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

// Rebuild and publish the DSP chains when the signal topology changed.
//
// Driven by walking rather than by a dirty flag someone has to remember to
// set: a missed flag leaves the audio thread running the previous patch, and
// nothing about the sound says which edit failed to arrive.
void PhGraphExecutor::syncSignalChain() {
  const PhGraphContainer &container = _impl->contents;
  const std::vector<std::string> buses = phSignalBuses(container);
  if (buses.empty()) {
    _impl->silence();
    return;
  }
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!server)
    return;

  // On the mixer first: that opens the devices, which decide the format.
  std::erase_if(_impl->programs, [&](const auto &entry) {
    if (std::ranges::find(buses, entry.first) != buses.end())
      return false;
    server->removeProgram(entry.second);
    return true;
  });
  bool added = false;
  for (const std::string &bus : buses) {
    auto &program = _impl->programs[bus];
    if (program)
      continue;
    program = std::make_shared<PhAudioProgram>();
    server->addProgram(program, bus);
    added = true;
  }

  const Impl::SignalState state{
      phSignalChainSignature(container), server->mixLayoutVersion(),
      server->format().sampleRate, server->format().channels};
  if (!added && _impl->compiled == state)
    return;
  _impl->compiled = state;

  const auto compile = [&](const std::string &bus, int latency) {
    PhAudioProcessSetup setup;
    setup.sampleRate = state.sampleRate;
    setup.inputChannels = server->busChannels(bus);
    setup.outputChannels = setup.inputChannels;
    return phBuildSignalChain(container, setup, bus, latency);
  };
  std::vector<PhSignalChainBuild> builds;
  for (const std::string &bus : buses)
    builds.push_back(compile(bus, 0));
  // What the patch plays on several buses is heard at once: they are all as
  // late as the latest. An effect on a bus holds up only that one.
  const auto isAdded = [](const PhSignalChainBuild &build) {
    return build.chain && !build.chain->takesInput();
  };
  int latency = 0;
  for (const PhSignalChainBuild &build : builds)
    if (isAdded(build))
      latency = std::max(latency, build.latency);

  std::string error;
  for (size_t i = 0; i < buses.size(); ++i) {
    PhSignalChainBuild &build = builds[i];
    if (isAdded(build) && build.latency < latency)
      build = compile(buses[i], latency);
    if (!build.error.empty())
      error = build.error;
    phShowSignalLatency(container, buses[i],
                        static_cast<double>(build.latency) /
                            std::max(1, state.sampleRate));
    // One that cannot be built is an empty one: silence, or the bus as it is.
    _impl->programs[buses[i]]->publish(std::move(build.chain));
  }

  // Said once per topology, not once per frame: the graph is edited by hand
  // and spends most of its time halfway to somewhere.
  if (!error.empty() && error != _impl->signalError)
    PH_LOG_WARN("Signal chain not built: {}", error);
  _impl->signalError = error;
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
  std::erase(_impl->pulsed, port->node());
  if (_impl->followed)
    _impl->followed->erase(port->node());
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
    auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
    _impl->moment =
        audio ? audio->mixTime() + PhShowClock::lead(PhGraph::kStartLead)
              : -1.0;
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
  if (_impl->run)
    _impl->silence();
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
  _impl->silence();
  _impl->followed.reset();
  _impl->pulsed.clear();
  _impl->written.clear();
  _impl->inputRevisions.clear();
  _impl->execOutputRevisions.clear();
  _impl->execQueue.clear();
  _impl->nextExecQueue.clear();
  // Pulses given before are over: started again, the nodes would pass on
  // their last ones.
  for (auto *node : phNodesSteppedWith(_impl->contents))
    for (const auto *output : node->outputs())
      if (output->isExec())
        _impl->execOutputRevisions[output->id()] = output->revision();
}

void PhGraphExecutor::startOver() {
  // A node counting its pulses from 0 again would not fire on a count its
  // output still has, and one that looks afresh for what triggers it would take
  // the last pulse of before, still on its input, for a new one.
  for (auto *node : phNodesSteppedWith(_impl->contents))
    for (auto *port : node->allPorts())
      if (port->isExec())
        port->forgetPulses();
  reset();
}
