#include "scene/graph/run/PhGraphRunner.hpp"

#include "scene/PhSceneIdRemap.hpp"
#include "scene/graph/PhGraphArchive.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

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

// Steps the instance until nothing is left to do, and says how that ended.
PhGraphRunState runToEnd(PhGraphScene &scene, PhGraphRun &run,
                         const PhGraphRunRequest &request,
                         Clock::time_point start, std::string &error) {
  constexpr auto kShortest = std::chrono::milliseconds(1);
  constexpr auto kLongest = std::chrono::milliseconds(20);
  auto nap = kShortest;
  auto last = Clock::now();
  const double timeout = request.definition->signature.timeout;
  for (;;) {
    if (run.failed()) {
      error = run.failure();
      return PhGraphRunState::Failed;
    }
    if (request.stop.stop_requested()) {
      error = "stopped";
      return PhGraphRunState::Stopped;
    }
    if (scene.isIdle())
      break;
    if (secondsSince(start) > timeout) {
      error = std::format("took longer than {} s", timeout);
      return PhGraphRunState::Stopped;
    }
    if (!scene.hasPulses())
      nap = run.waitForWork(nap) ? kShortest : std::min(nap * 2, kLongest);
    const auto now = Clock::now();
    scene.update(std::chrono::duration<double>(now - last).count());
    last = now;
  }
  if (request.definition->hasOutput && !run.hasOutput()) {
    error = "it came to rest without reaching its Graph Output";
    return PhGraphRunState::NoOutput;
  }
  return PhGraphRunState::Succeeded;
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
  else if (definition.execution != PhGraphExecution::PerEvent)
    info.error = "it runs continuously: set its execution to PerEvent to run "
                 "it per event";
  else if (request.depth >= kDeepest)
    info.error = std::format("workflows call each other {} deep", kDeepest);
  else if (trigger.empty())
    info.error = "it has no Graph Input to be called through";
  if (!info.error.empty())
    return info;

  const auto start = Clock::now();
  // Ids of its own: the registry finds an object by its id, and the same
  // graph may be open in the editor and running many times over.
  PhArchive archive = definition.archive;
  const auto ids = PhSceneIdRemap::freshen(archive);

  auto run = std::make_shared<PhGraphRun>();
  run->depth = request.depth;
  run->stop = request.stop;
  PhGraphScene scene;
  scene.beginRun(run);
  PhGraphNode *starter = nullptr;
  if (PhGraphArchive::loadScene(scene, archive))
    if (const auto id = ids.find(trigger); id != ids.end())
      starter = scene.findNodeRecursive(id->second);
  if (!starter) {
    info.error = "the graph could not be read";
    return info;
  }

  scene.load();
  scene.start();
  // Once before the event, so nodes that work out a value have one.
  scene.update(0.0);
  starter->startRun(request.input);
  info.state = runToEnd(scene, *run, request, start, info.error);
  if (run->failed()) {
    info.nodeName = run->failedNodeName();
    // Inside a part the file knows only the node that is the part.
    for (const PhGraphNode *node = scene.findNodeRecursive(run->failedNode());
         node && info.nodeId.empty(); node = node->getParent())
      if (const auto id =
              std::ranges::find(ids, node->getId(),
                                [](const auto &entry) { return entry.second; });
          id != ids.end())
        info.nodeId = id->first;
  }
  info.output = PhVariant(
      std::make_shared<std::map<std::string, PhVariant>>(run->output()));
  info.duration = secondsSince(start);
  // Stops what is still at work before the instance goes.
  scene.stop();
  scene.unload();
  return info;
}
