#include "scene/PhSlowStepLog.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kLook = std::chrono::milliseconds(500);
// Of the parts and of the objects a line names; and none that took less.
constexpr size_t kNamed = 3;
constexpr float kWorthNamingMs = 0.1f;

const char *nameOf(PhStepPart part) {
  switch (part) {
  case PhStepPart::Edits:
    return "edits";
  case PhStepPart::Update:
    return "updating";
  case PhStepPart::Physics:
    return "physics";
  case PhStepPart::Content:
    return "taking content";
  case PhStepPart::Drawing:
    return "drawing";
  case PhStepPart::Views:
    return "editor's views";
  case PhStepPart::Gpu:
    return "waiting for the GPU";
  case PhStepPart::Rest:
  case PhStepPart::Scenes:
  case PhStepPart::Outputs:
    break;
  }
  return "the rest";
}

// "updating 36.2 ms, drawing 2.0 ms"
std::string partsOf(const PhStepRecord &step) {
  std::vector<PhStepPart> parts;
  for (size_t i = 0; i < kPhStepParts; ++i) {
    const auto part = static_cast<PhStepPart>(i);
    // The two that are on purpose are no part of what it took.
    if (part != PhStepPart::Scenes && part != PhStepPart::Outputs &&
        step.ms(part) >= kWorthNamingMs)
      parts.push_back(part);
  }
  std::ranges::stable_sort(parts, std::greater(),
                           [&](PhStepPart part) { return step.ms(part); });
  std::string text;
  for (size_t i = 0; i < std::min(kNamed, parts.size()); ++i)
    text += std::format("{}{} {:.1f} ms", i ? ", " : "", nameOf(parts[i]),
                        step.ms(parts[i]));
  return text;
}

// "Wall (ParticleEmitter) 34.1 ms, Door (Script) 2.1 ms"
std::string objectsOf(const PhSlowStep &slow) {
  std::string text;
  for (size_t i = 0; i < std::min(kNamed, slow.heaviest.size()); ++i) {
    const PhStepCost &cost = slow.heaviest[i];
    if (cost.totalMs() < kWorthNamingMs)
      break;
    text += std::format("{}{} ({}) {:.1f} ms", i ? ", " : "",
                        cost.name.empty() ? "unnamed" : cost.name,
                        cost.typeName, cost.totalMs());
  }
  return text;
}

// A component mostly has no name: it goes by its node's. Now, while the scene
// is open.
void nameByNode(PhSlowStep &slow, const PhSceneObjectDirectory &objects) {
  for (PhStepCost &cost : slow.heaviest)
    if (const auto *object = objects.findObject(cost.id);
        object && object->objectKind == PhSceneObjectKind::Component)
      if (const auto *node = objects.findObject(object->parentId))
        cost.name = node->name;
}

struct Seen {
  std::string title;
  uint64_t lastStep = 0;
  // Not written yet: how many, since when, and the longest of them.
  size_t slowSteps = 0;
  Clock::time_point since;
  std::optional<PhSlowStep> longest;
  std::optional<Clock::time_point> written;

  void take(const PhSceneInfo &info, const PhSceneRuntime &runtime) {
    title = info.title();
    const PhStepProfile &profile = runtime.profile();
    const auto steps = profile.steps(lastStep);
    if (steps.empty())
      return;
    const uint64_t before = std::exchange(lastStep, steps.back().number);
    const auto slow = std::ranges::count_if(steps, &PhStepRecord::isSlow);
    if (slow == 0)
      return;
    if (slowSteps == 0)
      since = Clock::now() - kLook;
    slowSteps += static_cast<size_t>(slow);
    // One that has come in since is of the next look.
    bool another = false;
    for (const PhSlowStep &each : profile.slowSteps())
      if (each.step.number > before && each.step.number <= lastStep &&
          (!longest || each.step.stepMs > longest->step.stepMs)) {
        longest = each;
        another = true;
      }
    if (!another)
      return;
    if (const auto objects = runtime.latestObjectDirectory())
      nameByNode(*longest, *objects);
  }

  void write() {
    if (!longest)
      return;
    const PhStepRecord &step = longest->step;
    const double seconds =
        std::chrono::duration<double>(Clock::now() - since).count();
    const std::string which =
        slowSteps == 1 ? std::string("a frame took")
                       : std::format("{} frames within {:.0f} s took too "
                                     "long, the longest",
                                     slowSteps, std::ceil(seconds));
    std::string line = std::format("Slow: {}: {} {:.1f} ms of the {:.1f} it "
                                   "has",
                                   title, which, step.stepMs, step.frameMs);
    if (const std::string parts = partsOf(step); !parts.empty())
      line += ": " + parts;
    if (step.gpuMs >= kWorthNamingMs)
      line += std::format("; the GPU worked {:.1f} ms", step.gpuMs);
    if (const std::string objects = objectsOf(*longest); !objects.empty())
      line += ". Heaviest: " + objects;
    PH_LOG_WARN("{}", line);
    slowSteps = 0;
    longest.reset();
    written = Clock::now();
  }
};

} // namespace

struct PhSlowStepLog::Impl {
  std::chrono::milliseconds every;
  PhStepProfile::Watch steps;
  PhGpuMeter::Watch gpu;
  std::map<std::string, Seen> scenes; // by id
  std::mutex mutex;
  std::condition_variable_any wake;
  std::jthread thread; // last: it goes before what it reads

  void look(bool last) {
    const auto *server = PhEngine::instance().findSubsystem<PhSceneServer>();
    if (!server)
      return;
    const auto infos = server->sceneInfos();
    // A scene that was closed has said all it will.
    for (auto it = scenes.begin(); it != scenes.end();)
      if (std::ranges::find(infos, it->first, &PhSceneInfo::id) ==
          infos.end()) {
        it->second.write();
        it = scenes.erase(it);
      } else {
        ++it;
      }
    const auto now = Clock::now();
    for (const PhSceneInfo &info : infos) {
      const auto runtime = server->findRuntimeForSceneId(info.id);
      if (!runtime)
        continue;
      Seen &seen = scenes[info.id];
      seen.take(info, *runtime);
      if (last || !seen.written || now - *seen.written >= every)
        seen.write();
    }
  }
};

PhSlowStepLog::PhSlowStepLog(std::chrono::milliseconds every)
    : _impl(std::make_unique<Impl>()) {
  _impl->every = every;
  _impl->thread = std::jthread([impl = _impl.get()](std::stop_token stop) {
    while (!stop.stop_requested()) {
      std::unique_lock lock(impl->mutex);
      impl->wake.wait_for(lock, stop, kLook, [] { return false; });
      lock.unlock();
      impl->look(stop.stop_requested());
    }
  });
}

PhSlowStepLog::~PhSlowStepLog() = default;
