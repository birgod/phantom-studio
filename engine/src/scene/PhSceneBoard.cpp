#include "scene/PhSceneBoard.hpp"

#include "PhEngine.hpp"
#include "core/PhHostClock.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "resource/PhResource.hpp"
#include "resource/PhResourceServer.hpp"

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace {

struct Board {
  std::mutex mutex;
  std::condition_variable stepped;
  // Frames handed to devices by every output, and its signal.
  uint64_t presents = 0;
  std::condition_variable presentedSignal;
  // Frames published for outputs, and its signal; _any so a stop wakes it.
  uint64_t frames = 0;
  std::condition_variable_any framePublished;
  std::map<std::string, PhSceneBoard::SceneEntry> scenes;
  std::map<std::string, uint64_t> steps;
  std::map<std::string, int64_t> stepTimes;
  // Bumped by every publish and forget: the dependencies only need working
  // out again when it moves.
  uint64_t version = 0;
  uint64_t computedVersion = ~0ull;
  std::vector<PhSceneDependency> dependencies;
  std::vector<PhSceneDependency> flowEdges;
  // The scenes with an output, and the display each goes out on
  // (setOutputScenes).
  std::map<std::string, std::shared_ptr<PhDisplayClock>> outputScenes;
};

// ⚠️ Never destroyed. A runtime posts to the board from its destructor, and a
// runtime can outlive any function-local static -- one held by a static of its
// own is torn down at exit in no order this could rely on. A board destroyed
// first is a dead mutex: an access violation, or a hang, on the way out.
Board &board() {
  static Board *instance = new Board;
  return *instance;
}

// The ids of the resources a resource refers to: a material's textures. One
// level is all a scene needs looked through -- a component points at a
// material, the material at the texture a camera draws.
std::vector<std::string> referencedResources(const PhObject &object) {
  std::vector<std::string> ids;
  PhTypeInfo *type = object.typeInfo();
  if (!type)
    return ids;
  // Walk the type and its bases: the texture slots of a material are declared
  // on the material, but a subclass may add more. A base's properties are read
  // through the base's own pointer, as the archive does.
  std::function<void(void *, PhTypeInfo *)> walk = [&](void *instance,
                                                       PhTypeInfo *t) {
    for (size_t i = 0; i < t->propertyCount(); ++i) {
      const PhPropertyInfo *property = t->getPropertyAt(i);
      if (!property || !property->refType())
        continue;
      const PhVariant value = property->getValue(instance);
      const PhObject *target = nullptr;
      if (auto held = value.objectRef())
        target = static_cast<const PhObject *>(held.get());
      else if (value.isRawRef())
        target = static_cast<const PhObject *>(value.rawPtr());
      if (target)
        ids.push_back(target->id());
    }
    for (const PhBaseClassInfo &base : t->baseClasses())
      if (void *basePtr = base.cast(instance))
        walk(basePtr, base.type());
  };
  walk(const_cast<PhObject *>(&object), type);
  return ids;
}

std::vector<PhSceneDependency>
inferDependencies(const std::vector<PhSceneBoard::SceneEntry> &scenes,
                  const std::vector<PhSceneDependency> &flowEdges) {
  std::vector<PhSceneDependency> edges;
  const auto addEdge = [&](PhSceneDependency edge) {
    if (edge.upstreamSceneId == edge.downstreamSceneId)
      return; // within a scene, the draw order already handles it
    for (const auto &existing : edges)
      if (existing.upstreamSceneId == edge.upstreamSceneId &&
          existing.downstreamSceneId == edge.downstreamSceneId &&
          existing.viaId == edge.viaId)
        return;
    edges.push_back(std::move(edge));
  };

  // Every camera, and the scene it is in.
  struct Camera {
    std::string sceneId;
    std::string label;
  };
  std::unordered_map<std::string, Camera> cameras;
  // Every render texture something draws into, and the scenes drawing it.
  std::unordered_map<std::string, std::set<std::string>> writers;
  std::unordered_map<std::string, std::string> textureNames;
  for (const auto &scene : scenes) {
    if (!scene.directory)
      continue;
    for (const char *type :
         {"CameraComponent3d", "CameraComponent2d", "UvCameraComponent3d"})
      for (const auto *entry : scene.directory->objectsOf(type)) {
        const auto *node = scene.directory->findObject(entry->parentId);
        const std::string &name =
            node && !node->name.empty() ? node->name : entry->name;
        cameras[entry->id] = {
            scene.id, scene.name.empty() ? name : scene.name + " / " + name};
        // A layer may name the camera's node instead
        // (PhCameraFeed::findCamera).
        if (!entry->parentId.empty())
          cameras[entry->parentId] = cameras[entry->id];
      }
    // Of thousands of objects only the few of a type that has one: this is
    // done again after every step.
    for (const auto *one : scene.directory->oneOfEachType()) {
      if (!std::ranges::count(one->editableProperties, "targetTexture"))
        continue;
      for (const auto *entry : scene.directory->objectsOf(one->typeName))
        for (const auto &ref : entry->resourceReferences)
          if (ref.propertyName == "targetTexture" && !ref.resourceId.empty()) {
            writers[ref.resourceId].insert(scene.id);
            textureNames[ref.resourceId] = ref.resourceName;
          }
    }
  }

  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  // The render textures among what a resource holds, looked up once for all
  // the objects that have it.
  std::unordered_map<std::string, std::vector<std::string>> writtenIn;
  const auto writtenInside =
      [&](const std::string &resourceId) -> const std::vector<std::string> & {
    const auto [found, isNew] = writtenIn.try_emplace(resourceId);
    if (isNew && resources)
      if (const auto resource = resources->findById(resourceId))
        for (std::string &inner : referencedResources(*resource))
          if (writers.contains(inner))
            found->second.push_back(std::move(inner));
    return found->second;
  };
  for (const auto &scene : scenes) {
    if (!scene.directory)
      continue;
    // A layer showing a camera.
    for (const auto *entry :
         scene.directory->objectsOf("CameraSourceLayerComponent"))
      if (auto it = entry->propertyValues.find("sourceCamera");
          it != entry->propertyValues.end() && it->second.isString())
        if (auto camera = cameras.find(it->second.toString());
            camera != cameras.end())
          addEdge({camera->second.sceneId, scene.id,
                   PhSceneDependencyKind::CameraFeed, camera->first,
                   camera->second.label});

    // A render texture shown, directly or through a material.
    if (writers.empty())
      continue;
    for (const auto &entry : scene.directory->objects) {
      const auto readTexture = [&](const std::string &textureId) {
        auto written = writers.find(textureId);
        if (written == writers.end())
          return;
        for (const auto &writer : written->second)
          addEdge({writer, scene.id, PhSceneDependencyKind::RenderTexture,
                   textureId, textureNames[textureId]});
      };
      for (const auto &ref : entry.resourceReferences) {
        if (ref.propertyName == "targetTexture" || ref.resourceId.empty())
          continue;
        readTexture(ref.resourceId);
        for (const std::string &inner : writtenInside(ref.resourceId))
          readTexture(inner);
      }
    }
  }

  for (const auto &scene : scenes)
    for (const std::string &played : scene.plays)
      for (const auto &other : scenes)
        if (other.id == played && other.id != scene.id)
          addEdge({other.id, scene.id, PhSceneDependencyKind::Timeline,
                   other.id, other.name});

  for (const PhSceneDependency &edge : flowEdges)
    addEdge(edge);

  // Whether anything leads from `from` back to `to`: such an edge closes a
  // loop, and two scenes each waiting for the other would only time out.
  const auto reaches = [&](const std::string &from, const std::string &to) {
    std::vector<std::string> pending{from};
    std::unordered_set<std::string> seen;
    while (!pending.empty()) {
      const std::string current = pending.back();
      pending.pop_back();
      if (current == to)
        return true;
      if (!seen.insert(current).second)
        continue;
      for (const auto &edge : edges)
        if (edge.upstreamSceneId == current &&
            edge.kind != PhSceneDependencyKind::Timeline)
          pending.push_back(edge.downstreamSceneId);
    }
    return false;
  };
  const auto entryOf = [&](const std::string &id) -> const auto * {
    for (const auto &scene : scenes)
      if (scene.id == id)
        return &scene;
    return static_cast<const PhSceneBoard::SceneEntry *>(nullptr);
  };
  for (auto &edge : edges)
    edge.inLoop = edge.kind != PhSceneDependencyKind::Timeline &&
                  reaches(edge.downstreamSceneId, edge.upstreamSceneId);
  for (auto &edge : edges) {
    const auto *up = entryOf(edge.upstreamSceneId);
    const auto *down = entryOf(edge.downstreamSceneId);
    if (edge.kind == PhSceneDependencyKind::Timeline) {
      edge.policy = PhSceneSyncPolicy::Latest;
      edge.latestReason = "the scene is played, not shown, by this";
    } else if (edge.sync == PhSceneWireSync::Latest) {
      edge.policy = PhSceneSyncPolicy::Latest;
      edge.latestReason = "the wire is set to";
    } else if (edge.sync == PhSceneWireSync::Wait && !edge.inLoop) {
      edge.policy = PhSceneSyncPolicy::Wait;
    } else if (down && !down->waitForSources) {
      edge.policy = PhSceneSyncPolicy::Latest;
      edge.latestReason = "the scene is set not to wait for its sources";
    } else if (up && down && up->targetFps > 0.0f && down->targetFps > 0.0f &&
               up->targetFps < down->targetFps) {
      // Waiting would hold the faster scene to the slower one's rate.
      edge.policy = PhSceneSyncPolicy::Latest;
      edge.latestReason = "the source runs at a lower frame rate";
    } else if (edge.inLoop) {
      edge.policy = PhSceneSyncPolicy::Latest;
      edge.latestReason = "the scenes use each other's pictures";
    }
  }
  return edges;
}

} // namespace

void PhSceneBoard::publishScene(SceneEntry entry) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  const std::string id = entry.id;
  b.scenes[id] = std::move(entry);
  ++b.version;
}

void PhSceneBoard::forgetScene(const std::string &sceneId) {
  auto &b = board();
  {
    std::lock_guard lock(b.mutex);
    b.scenes.erase(sceneId);
    b.steps.erase(sceneId);
    b.stepTimes.erase(sceneId);
    ++b.version;
  }
  // Anyone waiting for it stops: it will not step again.
  b.stepped.notify_all();
}

std::shared_ptr<PhScenePlayer>
PhSceneBoard::playerOf(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  auto it = b.scenes.find(sceneId);
  return it != b.scenes.end() ? it->second.player : nullptr;
}

bool PhSceneBoard::plays(const std::string &sceneId, const std::string &other) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  std::vector<std::string> reached{sceneId};
  for (size_t i = 0; i < reached.size(); ++i) {
    const auto it = b.scenes.find(reached[i]);
    if (it == b.scenes.end())
      continue;
    for (const std::string &played : it->second.plays) {
      if (played == other)
        return true;
      if (std::ranges::find(reached, played) == reached.end())
        reached.push_back(played);
    }
  }
  return false;
}

bool PhSceneBoard::isOver(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  const auto it = b.scenes.find(sceneId);
  return it != b.scenes.end() && it->second.isOver;
}

void PhSceneBoard::stepped(const std::string &sceneId) {
  auto &b = board();
  {
    std::lock_guard lock(b.mutex);
    ++b.steps[sceneId];
    b.stepTimes[sceneId] = PhHostClock::now();
  }
  b.stepped.notify_all();
}

uint64_t PhSceneBoard::stepCount(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  auto it = b.steps.find(sceneId);
  return it != b.steps.end() ? it->second : 0;
}

int64_t PhSceneBoard::lastStepTimeNs(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  auto it = b.stepTimes.find(sceneId);
  return it != b.stepTimes.end() ? it->second : 0;
}

bool PhSceneBoard::waitForStep(const std::string &sceneId, uint64_t seen,
                               std::chrono::steady_clock::time_point deadline) {
  auto &b = board();
  std::unique_lock lock(b.mutex);
  return b.stepped.wait_until(lock, deadline, [&] {
    if (!b.scenes.contains(sceneId))
      return true;
    auto it = b.steps.find(sceneId);
    return it != b.steps.end() && it->second > seen;
  });
}

void PhSceneBoard::presented() {
  auto &b = board();
  {
    std::lock_guard lock(b.mutex);
    ++b.presents;
  }
  b.presentedSignal.notify_all();
}

uint64_t PhSceneBoard::presentCount() {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  return b.presents;
}

bool PhSceneBoard::waitForPresent(
    uint64_t seen, std::chrono::steady_clock::time_point deadline) {
  auto &b = board();
  std::unique_lock lock(b.mutex);
  return b.presentedSignal.wait_until(lock, deadline,
                                      [&] { return b.presents > seen; });
}

void PhSceneBoard::framePublished() {
  auto &b = board();
  {
    std::lock_guard lock(b.mutex);
    ++b.frames;
  }
  b.framePublished.notify_all();
}

uint64_t PhSceneBoard::frameCount() {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  return b.frames;
}

void PhSceneBoard::waitForFrame(uint64_t seen,
                                std::chrono::steady_clock::time_point deadline,
                                std::stop_token stop) {
  auto &b = board();
  std::unique_lock lock(b.mutex);
  b.framePublished.wait_until(lock, stop, deadline,
                              [&] { return b.frames > seen; });
}

float PhSceneBoard::targetFps(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  auto it = b.scenes.find(sceneId);
  return it != b.scenes.end() ? it->second.targetFps : 0.0f;
}

std::vector<PhSceneBoard::SceneEntry> PhSceneBoard::scenes() {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  std::vector<SceneEntry> out;
  out.reserve(b.scenes.size());
  for (const auto &[_, scene] : b.scenes)
    out.push_back(scene);
  return out;
}

void PhSceneBoard::refreshDependencies() {
  auto &b = board();
  std::vector<SceneEntry> snapshot;
  std::vector<PhSceneDependency> flowEdges;
  uint64_t version = 0;
  {
    std::lock_guard lock(b.mutex);
    if (b.version == b.computedVersion)
      return;
    version = b.version;
    for (const auto &[_, scene] : b.scenes)
      snapshot.push_back(scene);
    flowEdges = b.flowEdges;
  }
  // Worked out without the lock: it reads materials, which takes time a
  // runtime finishing its step should not spend waiting.
  std::vector<PhSceneDependency> edges = inferDependencies(snapshot, flowEdges);
  std::lock_guard lock(b.mutex);
  b.dependencies = std::move(edges);
  b.computedVersion = version;
}

void PhSceneBoard::setFlowEdges(std::vector<PhSceneDependency> edges) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  b.flowEdges = std::move(edges);
  ++b.version;
}

std::vector<PhSceneDependency> PhSceneBoard::dependencies() {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  return b.dependencies;
}

void PhSceneBoard::setOutputScenes(
    std::map<std::string, std::shared_ptr<PhDisplayClock>> scenes) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  b.outputScenes = std::move(scenes);
}

bool PhSceneBoard::feedsOutput(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  std::vector<std::string> pending{sceneId};
  std::unordered_set<std::string> seen;
  while (!pending.empty()) {
    const std::string current = pending.back();
    pending.pop_back();
    if (!seen.insert(current).second)
      continue;
    if (b.outputScenes.contains(current))
      return true;
    for (const auto &edge : b.dependencies)
      if (edge.upstreamSceneId == current &&
          edge.kind != PhSceneDependencyKind::Timeline)
        pending.push_back(edge.downstreamSceneId);
  }
  return false;
}

std::shared_ptr<PhDisplayClock>
PhSceneBoard::displayClockOf(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  if (auto it = b.scenes.find(sceneId);
      it != b.scenes.end() && !it->second.followDisplay)
    return nullptr;
  // Down the edges a scene waits on, to the first scene that goes out: a
  // scene waited for draws for whatever the scene waiting on it draws for.
  std::vector<std::string> pending{sceneId};
  std::unordered_set<std::string> seen;
  while (!pending.empty()) {
    const std::string current = pending.back();
    pending.pop_back();
    if (!seen.insert(current).second)
      continue;
    if (auto it = b.outputScenes.find(current);
        it != b.outputScenes.end() && it->second)
      return it->second;
    for (const auto &edge : b.dependencies)
      if (edge.upstreamSceneId == current &&
          edge.policy == PhSceneSyncPolicy::Wait)
        pending.push_back(edge.downstreamSceneId);
  }
  return nullptr;
}

PH_REGISTRATION {
  PhEnum<PhSceneDependencyKind>("SceneDependencyKind")
      .module("Scene")
      .value("CameraFeed", PhSceneDependencyKind::CameraFeed)
      .value("RenderTexture", PhSceneDependencyKind::RenderTexture)
      .value("Timeline", PhSceneDependencyKind::Timeline)
      .value("Program", PhSceneDependencyKind::Program)
      .value("Wire", PhSceneDependencyKind::Wire);

  PhEnum<PhSceneWireSync>("SceneWireSync")
      .module("Scene")
      .value("Auto", PhSceneWireSync::Auto)
      .value("Wait", PhSceneWireSync::Wait)
      .value("Latest", PhSceneWireSync::Latest);

  PhEnum<PhSceneSyncPolicy>("SceneSyncPolicy")
      .module("Scene")
      .value("Wait", PhSceneSyncPolicy::Wait)
      .value("Latest", PhSceneSyncPolicy::Latest);

  PhType<PhSceneDependency>("SceneDependency")
      .module("Scene")
      .constructor<>()
      .property("upstreamSceneId", &PhSceneDependency::upstreamSceneId)
      .property("downstreamSceneId", &PhSceneDependency::downstreamSceneId)
      .property("kind", &PhSceneDependency::kind)
      .property("viaId", &PhSceneDependency::viaId)
      .property("viaName", &PhSceneDependency::viaName)
      .property("sync", &PhSceneDependency::sync)
      .property("policy", &PhSceneDependency::policy)
      .property("latestReason", &PhSceneDependency::latestReason)
      .property("inLoop", &PhSceneDependency::inLoop);
}

std::vector<PhSceneDependency>
PhSceneBoard::upstreamsOf(const std::string &sceneId) {
  auto &b = board();
  std::lock_guard lock(b.mutex);
  std::vector<PhSceneDependency> out;
  for (const auto &edge : b.dependencies)
    if (edge.downstreamSceneId == sceneId)
      out.push_back(edge);
  return out;
}
