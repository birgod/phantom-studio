#include "scene/graph/run/PhGraphRunner.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhImage.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphTaskNode.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/nodes/flow/PhWaitAllNode.hpp"
#include "scene/graph/run/PhGraphInstance.hpp"
#include "scene/graph/run/PhGraphRunRecord.hpp"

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
std::string waitingIn(const PhGraphScene &scene) {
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
  for (const auto *node : instance.scene().getAllNodesRecursive()) {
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
  if (PhGraphTaskNode::taskAround(*from) || PhGroupNode::apartAround(*from))
    return "\"" + from->getName() +
           "\" runs inside a Task or a For Each: run from that";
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
  instance.scene().processNode(from);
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
    if (!instance.scene().hasPulses())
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
  if (error = waitingIn(instance.scene()); !error.empty())
    return PhGraphRunState::NoOutput;
  if (request.definition->hasOutput) {
    error = "it came to rest without reaching its Graph Output";
    return PhGraphRunState::NoOutput;
  }
  return PhGraphRunState::Succeeded;
}

// Steps the instance at the pace of a scene until its Task is over.
PhGraphRunInfo runTask(PhGraphScene &scene, const PhGraphRunRequest &request,
                       PhGraphRunInfo told) {
  constexpr auto kFrame = std::chrono::microseconds(16667);
  constexpr auto kTells = std::chrono::milliseconds(200);
  scene.startTask(request.input);
  auto last = Clock::now();
  auto tells = last;
  bool asked = false;
  // Held: it lets go of it as it ends.
  while (const auto run = scene.run()) {
    if (!asked && request.stop.stop_requested()) {
      asked = true;
      scene.cancelTask();
    }
    // Until the next frame, or a node's work is done.
    run->waitForWork(std::chrono::ceil<std::chrono::milliseconds>(
        std::max(Clock::duration::zero(), last + kFrame - Clock::now())));
    const auto now = Clock::now();
    scene.update(std::chrono::duration<double>(now - last).count());
    last = now;
    if (request.progress && now >= tells) {
      tells = now + kTells;
      told.state = PhGraphRunState::Running;
      told.output = scene.taskOutputs();
      told.duration = scene.taskInfo().duration;
      request.progress(told);
    }
  }
  return scene.taskInfo();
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
  else if (definition.execution == PhGraphExecution::Continuous)
    info.error = "it runs continuously, so a run of it would never end: set "
                 "its execution to Task or PerEvent";
  else if (request.outer && request.outer->depth() + 1 >= kDeepest)
    info.error = std::format("workflows call each other {} deep", kDeepest);
  else if (trigger.empty())
    info.error = "it has no Graph Input to be called through";
  if (!info.error.empty())
    return info;

  const bool isTask = definition.execution == PhGraphExecution::Task;
  const auto start = Clock::now();
  auto run = std::make_shared<PhGraphRun>();
  run->outer = request.outer;
  run->id = request.id;
  run->stop = request.stop;
  if (!isTask)
    run->record = request.record;
  run->handoff = request.handoff;
  PhGraphInstance instance(definition.archive, definition.name, run);
  PhGraphScene &scene = instance.scene();
  PhGraphNode *starter = instance.node(trigger);
  if (!starter) {
    info.error = "the graph could not be read";
    return info;
  }

  std::string failedNode;
  if (isTask) {
    // It has a run of its own, from its start.
    scene.beginRun(nullptr);
    instance.open();
    const PhGraphRunInfo task = runTask(scene, request, info);
    info.state = task.state;
    info.error = task.error;
    info.output = scene.taskOutputs();
    info.nodeName = task.nodeName;
    failedNode = task.nodeId;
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
