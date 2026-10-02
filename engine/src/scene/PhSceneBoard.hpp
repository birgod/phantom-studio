#pragma once

#include "PhApi.hpp"
#include "PhScene.hpp"
#include "PhSceneObjectDirectory.hpp"
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// How one scene uses another's pictures.
enum class PhSceneDependencyKind {
  // A layer showing a camera of the other scene (PhCamera3dSourceComponent2d).
  CameraFeed,
  // A render texture the other scene draws into and this one shows.
  RenderTexture,
};

// What the downstream scene does about it each step.
enum class PhSceneSyncPolicy {
  // Wait -- briefly -- for the upstream scene's step of the same moment, then
  // draw with it. Two scenes at one rate then move in step instead of beating
  // against each other.
  Wait,
  // Take whatever the upstream scene last drew, without waiting.
  Latest,
};

// One scene drawing with another's picture. Inferred from what the scenes
// refer to, never typed in: an order typed in has to be kept in step with the
// references by hand, and quietly undoes the point the moment it is not.
struct PH_API PhSceneDependency {
  std::string upstreamSceneId;
  std::string downstreamSceneId;
  PhSceneDependencyKind kind = PhSceneDependencyKind::CameraFeed;
  // What carries it: the camera component's id, or the render texture's.
  std::string viaId;
  std::string viaName;
  // In effect, and why when it is not Wait.
  PhSceneSyncPolicy policy = PhSceneSyncPolicy::Wait;
  std::string latestReason;
  // Whether the downstream scene also feeds the upstream one, directly or
  // through others: such scenes cannot wait for each other, and have no order
  // to be drawn in either.
  bool inLoop = false;
};

// What every open scene says about itself, kept where any thread can read it.
//
// ⚠️ Not the scene server. A runtime asks what it depends on at the start of
// every step, and the server can be holding its lock while waiting on that very
// runtime (registering a scene creates its runtime under it). So each runtime
// posts its own snapshot here as it publishes, under a lock of this board's own
// that nothing is held across.
class PH_API PhSceneBoard {
public:
  struct SceneEntry {
    std::string id;
    std::string name;
    PhScene::SceneType type = PhScene::SceneType::Custom;
    float targetFps = 0.0f;
    bool waitForSources = true; // PhScene::waitForSources
    std::shared_ptr<const PhSceneObjectDirectory> directory;
  };

  // Posted by each scene's runtime, on its own thread.
  static void publishScene(SceneEntry entry);
  static void forgetScene(const std::string &sceneId);
  // One of the scene's steps is done as far as other scenes go: everything
  // they can take from it -- its render textures, its cameras' feeds -- has
  // been submitted. The editor's views of it may still be drawing. What a
  // downstream scene waits for.
  static void stepped(const std::string &sceneId);

  static uint64_t stepCount(const std::string &sceneId);
  // When the scene last finished a step (PhFrameStamp::now), 0 if never.
  static int64_t lastStepTimeNs(const std::string &sceneId);
  // Wait until the scene has finished a step beyond `seen`, or `deadline`.
  // True when it has. A scene that is not on the board at all is not waited
  // for.
  static bool waitForStep(const std::string &sceneId, uint64_t seen,
                          std::chrono::steady_clock::time_point deadline);

  static std::vector<SceneEntry> scenes();
  // The scene's target rate as it last published it, 0 if unknown.
  static float targetFps(const std::string &sceneId);

  // Work out the dependencies from what the scenes last published. Main thread
  // only: it looks inside materials, and materials are edited there. Cheap when
  // nothing was published since the last call.
  static void refreshDependencies();
  static std::vector<PhSceneDependency> dependencies();
  // The ones `sceneId` draws with.
  static std::vector<PhSceneDependency>
  upstreamsOf(const std::string &sceneId);
};
