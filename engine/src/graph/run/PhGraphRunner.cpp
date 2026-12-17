#include "graph/run/PhGraphRunner.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhImage.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhStartableNode.hpp"
#include "graph/nodes/flow/PhWaitAllNode.hpp"
#include "graph/run/PhGraphInstance.hpp"
#include "graph/run/PhGraphRunRecord.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>

namespace {

using Clock = std::chrono::steady_clock;

// Workflows calling each other without end.
constexpr int kDeepest = 16;

double secondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

// The Wait All nodes some of whose pulses came, and some not.
std::string waitingIn(const PhGraph &scene) {
  std::string waiting;
  for (const auto *node : scene.getAllNodesRecursive())
    if (const auto *wait = dynamic_cast<const PhWaitAllNode *>(node);
        wait && wait->isWaiting())
      waiting += (waiting.empty() ? "" : "; ") + wait->waitsFor();
  return waiting;
}

// Data that means the same in another run. Not a link between nodes (an
// agent's to its tools), nor what points into the instance it was made in.
bool isKept(const PhVariant &value) {
  return value.isNull() || value.isBool() || value.isNumeric() ||
         value.isString() || phIsStructured(value) ||
         value.holdsType<PhImage>() || value.holdsType<PhByteArray>() ||
         value.holdsType<PhDateTime>();
}

PhGraphRunValues valuesOf(PhGraphInstance &instance) {
  std::unordered_map<std::string, std::string> files;
  for (const auto &[file, own] : instance.ids())
    files.emplace(own, file);
  PhGraphRunValues values;
  for (const auto *node : instance.graph().getAllNodesRecursive()) {
    const auto file = files.find(node->getId());
    if (file == files.end())
      continue;
    for (const auto *output : node->getOutputs())
      if (output->isData() && output->value().isValid() &&
          isKept(output->value()))
        values[file->second][output->getName()] = output->value();
  }
  return values;
}

// The node runs as its first exec input pulsed would have it, the others
// holding what they gave in the earlier run. Why not, when it cannot.
std::string resumeFrom(PhGraphInstance &instance,
                       const PhGraphRunRequest &request) {
  PhGraphNode *from = instance.node(request.from);
  if (!from)
    return "the graph has no such node";
  if (PhStartableNode::startableAround(*from) ||
      PhContainerNode::apartAround(*from))
    return "\"" + from->getName() +
           "\" runs inside a Graph node or a For Each: run from that";
  const auto inputs = from->getInputs();
  const auto pulse = std::ranges::find_if(inputs, &PhGraphPort::isExec);
  if (pulse == inputs.end())
    return "\"" + from->getName() +
           "\" has no exec input: it runs as what it is given changes";
  // Not instance.begin: the node's run is recorded as it runs.
  PhGraphRunRecord *record = instance.run().record.get();
  if (record)
    record->begin();
  if (request.resume)
    for (const auto &[file, outputs] : *request.resume) {
      PhGraphNode *node = file == request.from ? nullptr : instance.node(file);
      if (!node)
        continue;
      for (const auto &[name, value] : outputs)
        if (auto *output = node->findOutput(name); output && output->isData())
          output->setValue(value);
      if (record)
        record->kept(*node);
    }
  (*pulse)->receivePulse();
  instance.graph().processNode(from);
  return {};
}

// Steps the instance until nothing is left to do, and says how that ended.
PhGraphRunState runToEnd(PhGraphInstance &instance,
                         const PhGraphRunRequest &request,
                         Clock::time_point start, std::string &error) {
  constexpr auto kShortest = std::chrono::milliseconds(1);
  constexpr auto kLongest = std::chrono::milliseconds(20);
  PhGraphRun &run = instance.run();
  auto nap = kShortest;
  auto last = Clock::now();
  double due = 0.0;
  const double timeout = request.definition->signature.timeout;
  while (!instance.step(due)) {
    if (timeout > 0.0 && secondsSince(start) > timeout) {
      error = std::format("took longer than {} s", timeout);
      return PhGraphRunState::Stopped;
    }
    if (!instance.graph().hasPulses())
      nap = run.waitForWork(nap) ? kShortest : std::min(nap * 2, kLongest);
    const auto now = Clock::now();
    due = std::chrono::duration<double>(now - last).count();
    last = now;
  }
  if (run.failed()) {
    error = run.failure();
    return PhGraphRunState::Failed;
  }
  if (request.stop.stop_requested()) {
    error = "stopped";
    return PhGraphRunState::Stopped;
  }
  if (run.hasOutput())
    return PhGraphRunState::Succeeded;
  if (error = waitingIn(instance.graph()); !error.empty())
    return PhGraphRunState::NoOutput;
  if (request.definition->hasOutput) {
    error = "it came to rest without reaching its Graph Output";
    return PhGraphRunState::NoOutput;
  }
  return PhGraphRunState::Succeeded;
}

// Steps the instance at the pace of a scene until it is over: its Graph Output
// finished, it was ended, or nothing is left going on in it.
PhGraphRunInfo runSession(PhGraph &scene, const PhGraphRunRequest &request,
                          PhGraphRunInfo told,
                          std::shared_ptr<PhGraphRun> run) {
  constexpr auto kFrame = std::chrono::microseconds(16667);
  constexpr auto kTells = std::chrono::milliseconds(200);
  if (run->record)
    run->record->begin();
  scene.beginSession(request.input, std::move(run));
  auto last = Clock::now();
  auto tells = last;
  bool asked = false;
  // Held: it lets go of it as it ends.
  while (const auto run = scene.run()) {
    if (!asked && request.stop.stop_requested()) {
      asked = true;
      scene.endSession(PhGraphRunState::Stopped);
    }
    // Until the next frame, or a node's work is done.
    run->waitForWork(std::chrono::ceil<std::chrono::milliseconds>(
        std::max(Clock::duration::zero(), last + kFrame - Clock::now())));
    const auto now = Clock::now();
    scene.updateNode(std::chrono::duration<double>(now - last).count());
    last = now;
    // At rest without finishing: nothing would ever finish it.
    if (!asked && scene.isIdle() &&
        scene.sessionInfo().state == PhGraphRunState::Running) {
      asked = true;
      std::string why = waitingIn(scene);
      if (why.empty() && request.definition->hasOutput)
        why = "it came to rest without reaching its Graph Output";
      scene.endSession(why.empty() ? PhGraphRunState::Succeeded
                                   : PhGraphRunState::NoOutput,
                       why);
    }
    if (request.progress && now >= tells) {
      tells = now + kTells;
      told.state = PhGraphRunState::Running;
      told.output = scene.sessionOutputs();
      told.duration = scene.sessionInfo().duration;
      request.progress(told);
    }
  }
  return scene.sessionInfo();
}

} // namespace

PhGraphRunInfo phRunGraph(const PhGraphRunRequest &request) {
  PhGraphRunInfo info;
  const PhGraphDefinition &definition = *request.definition;
  info.graph =
      definition.assetPath.empty() ? definition.name : definition.assetPath;
  info.input = request.input;
  info.startedAt = std::chrono::duration<double>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  info.state = PhGraphRunState::Failed;

  const std::string &trigger =
      request.trigger.empty() ? definition.inputNode : request.trigger;
  if (!definition.error.empty())
    info.error = definition.error;
  else if (!definition.isGraph &&
           definition.execution == PhGraphExecution::Continuous)
    info.error = "it runs continuously, so a run of it would never end: make "
                 "it OneShot";
  else if (request.outer && request.outer->depth() + 1 >= kDeepest)
    info.error = std::format("graphs call each other {} deep", kDeepest);
  else if (trigger.empty())
    info.error = "it has no Graph Input to be called through";
  if (!info.error.empty())
    return info;

  // A Graph runs as a part that is started does; running again from a node
  // of it, or a Graph Scene for an event, goes by events.
  const bool isStartable = definition.isGraph && request.from.empty();
  const auto start = Clock::now();
  auto run = std::make_shared<PhGraphRun>();
  run->outer = request.outer;
  run->id = request.id;
  run->stop = request.stop;
  run->record = request.record;
  run->handoff = request.handoff;
  PhGraphInstance instance(definition.archive, definition.name, run);
  PhGraph &scene = instance.graph();
  PhGraphNode *starter = instance.node(trigger);
  if (!starter) {
    info.error = "the graph could not be read";
    return info;
  }

  std::string failedNode;
  if (isStartable) {
    // It has a run of its own, from its start. Stepped whole, whatever its
    // file says: a Graph has no execution of its own.
    scene.setExecution(PhGraphExecution::Continuous);
    scene.beginRun(nullptr);
    instance.open();
    const PhGraphRunInfo ended = runSession(scene, request, info, run);
    info.state = ended.state;
    info.error = ended.error;
    if (request.values)
      *request.values = valuesOf(instance);
    info.output = scene.sessionOutputs();
    info.nodeName = ended.nodeName;
    failedNode = ended.nodeId;
  } else {
    instance.open();
    if (request.from.empty() || request.from == trigger)
      instance.begin(*starter, [&] { starter->startRun(request.input); });
    else if (info.error = resumeFrom(instance, request); !info.error.empty())
      return info;
    info.state = runToEnd(instance, request, start, info.error);
    if (request.values)
      *request.values = valuesOf(instance);
    info.output = PhVariant(
        std::make_shared<std::map<std::string, PhVariant>>(run->output()));
    info.nodeName = run->failedNodeName();
    failedNode = run->failedNode();
  }
  if (!failedNode.empty())
    info.nodeId = instance.fileId(failedNode);
  info.duration = secondsSince(start);
  return info;
}
