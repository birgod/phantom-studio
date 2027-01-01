#include "scene/graph/nodes/debug/PhPerformanceNode.hpp"

#include "PhEngine.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuMemory.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "graph/PhGraphPort.hpp"
#include "os/PhMemory.hpp"
#include "output/PhOutputServer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <algorithm>
#include <optional>

namespace {

constexpr int64_t kEveryNs = 500'000'000;

double megabytes(uint64_t bytes) {
  return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

} // namespace

struct PhPerformanceNode::Impl {
  std::string sceneId;

  // The GPU's part is known only while somebody asks for it.
  std::optional<PhStepProfile::Watch> steps;
  std::optional<PhGpuMeter::Watch> gpu;
  int64_t lastNs = 0;
  std::string measured; // the scene the two below are of
  uint64_t lastStep = 0;
  uint64_t droppedBefore = 0;

  // The scene's own, kept while it is looked at.
  void read(PhPerformanceNode &node, const PhSceneRuntime &runtime) {
    const PhSceneRuntime::StepTimes times = runtime.stepTimes();
    const float target = runtime.targetFPS();
    node.set("fps", runtime.currentFPS());
    node.set("targetFps", target);
    node.set("frameTime", times.stepMs);
    node.set("longestFrameTime", times.longestStepMs);
    node.set("load", target > 0.0f ? times.stepMs * target / 1000.0f : 0.0f);
    node.set("solveTime", times.solveMs);
    node.set("speed", times.speed);
    node.findOutput("late")->setValue(PhVariant(times.isLate));

    const std::string id = runtime.lifecycleSnapshot().sceneId;
    const uint64_t dropped = droppedFrames(id);
    const bool another = id != measured;
    // Counted anew by the outputs too, when their statistics are.
    if (another || dropped < droppedBefore)
      droppedBefore = another ? dropped : 0;
    node.set("droppedFrames", static_cast<double>(dropped - droppedBefore));

    const auto steps = runtime.profile().steps(another ? 0 : lastStep);
    measured = id;
    if (steps.empty())
      return;
    lastStep = steps.back().number;
    double gpuMs = 0.0;
    for (const PhStepRecord &step : steps)
      gpuMs += step.gpuMs;
    node.set("gpuTime", gpuMs / static_cast<double>(steps.size()));
  }

  static uint64_t droppedFrames(const std::string &sceneId) {
    const auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>();
    uint64_t dropped = 0;
    if (outputs)
      for (const PhOutputStats &output : outputs->outputStats())
        if (output.sceneId == sceneId)
          dropped += output.droppedFrames;
    return dropped;
  }
};

PhPerformanceNode::PhPerformanceNode() : _impl(std::make_unique<Impl>()) {
  setName("Performance");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("fps", "number");
  addOutput("targetFps", "number");
  addOutput("frameTime", "number");
  addOutput("longestFrameTime", "number");
  addOutput("load", "number");
  addOutput("solveTime", "number");
  addOutput("speed", "number");
  addOutput("late", "bool");
  addOutput("droppedFrames", "number");
  addOutput("gpuTime", "number");
  addOutput("gpuLoad", "number");
  addOutput("memory", "number");
  addOutput("gpuMemory", "number");
}

PhPerformanceNode::~PhPerformanceNode() = default;

const std::string &PhPerformanceNode::sceneId() const { return _impl->sceneId; }
void PhPerformanceNode::setSceneId(const std::string &id) {
  if (_impl->sceneId == id)
    return;
  _impl->sceneId = id;
  _impl->lastNs = 0;
  notifyPropertyChanged("sceneId");
}

std::string PhPerformanceNode::sceneOptions() const {
  std::string options;
  if (const auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>())
    for (const PhSceneInfo &scene : scenes->sceneInfos())
      options += scene.id + "\t" + scene.title() + "\n";
  return options;
}

void PhPerformanceNode::set(const char *output, double value) {
  findOutput(output)->setValue(PhVariant(value));
}

void PhPerformanceNode::onStart() {
  PhGraphNode::onStart();
  _impl->steps.emplace();
  _impl->gpu.emplace();
  _impl->lastNs = 0;
  _impl->measured.clear();
}

void PhPerformanceNode::onStop() {
  _impl->steps.reset();
  _impl->gpu.reset();
  PhGraphNode::onStop();
}

void PhPerformanceNode::process() {
  const int64_t now = PhHostClock::now();
  if (_impl->lastNs != 0 && now - _impl->lastNs < kEveryNs)
    return;
  _impl->lastNs = now;

  const auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  std::shared_ptr<PhSceneRuntime> other;
  const PhSceneRuntime *runtime = nullptr;
  if (_impl->sceneId.empty())
    runtime = PhSceneRuntime::stepping();
  if (!runtime && scenes) {
    // Chosen, or the node's own from a part of a graph that runs apart.
    other = _impl->sceneId.empty()
                ? scenes->findRuntimeForObject(id())
                : scenes->findRuntimeForSceneId(_impl->sceneId);
    runtime = other.get();
  }
  if (runtime) {
    _impl->read(*this, *runtime);
  } else {
    // Closed, it takes nothing.
    for (const char *output :
         {"fps", "targetFps", "frameTime", "longestFrameTime", "load",
          "solveTime", "speed", "gpuTime"})
      set(output, 0.0);
    findOutput("late")->setValue(PhVariant(false));
  }

  set("gpuLoad", std::max(0.0f, PhGpuMeter::load()));
  set("memory", megabytes(PhMemory::usedByProcess()));
  set("gpuMemory",
      megabytes(PhGpuMemory::textureBytes() + PhGpuMemory::bufferBytes()));
}

PH_REGISTRATION {
  PhType<PhPerformanceNode>("PerformanceNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Debug")
      .typeMeta(
          PhMeta::Description,
          "How well a scene keeps up, twice a second: its rate (fps, "
          "targetFps), what a frame takes in milliseconds (frameTime, "
          "longestFrameTime, gpuTime), how much of the time it has that is "
          "(load, 1: all of it), what its physics takes beside that "
          "(solveTime), how fast the scene goes (speed, 1: real time; less: "
          "in slow motion, waiting for the physics), whether it is late, and "
          "the frames its outputs dropped since the start (droppedFrames). Of "
          "the whole "
          "program: how busy it keeps the GPU (gpuLoad, 0 to 1, an estimate) "
          "and the megabytes it takes (memory, gpuMemory).")
      .property("sceneId", &PhPerformanceNode::sceneId,
                &PhPerformanceNode::setSceneId)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::OptionsMethod, "sceneOptions")
      .meta(PhMeta::Description,
            "The scene to measure; without one, the scene the node is in.")
      .method("sceneOptions", &PhPerformanceNode::sceneOptions)
      .meta(PhMeta::ReadOnly);
}
