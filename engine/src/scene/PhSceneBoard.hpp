#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneObjectDirectory.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

class PhDisplayClock;
class PhScenePlayer;

// How one scene uses another.
enum class PhSceneDependencyKind {
  // A layer showing a camera of the other scene
  // (PhCameraSourceLayerComponent).
  CameraFeed,
  // A render texture the other scene draws into and this one shows.
  RenderTexture,
  // A timeline here plays the other scene (PhTimelineTrackKind::Scene). It
  // draws nothing with it by that.
  Timeline,
  // A layer showing what a Scene Flow has on (PhProgramLayerComponent), which
  // is a picture of the other scene for now.
  Program,
  // A wire of a Scene Flow, from a picture of the other scene to a Scene Input
  // of this one (PhFlowSceneNode).
  Wire,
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

// What somebody asked for instead, of a wire they drew.
enum class PhSceneWireSync {
  Auto,   // as the two scenes are to each other (PhSceneDependency::policy)
  Wait,   // wherever waiting is possible at all: not in a loop
  Latest, // never wait
};

// One scene drawing with another's picture. Inferred from what the scenes
// refer to, or from the wires that give them what they draw with. Never an
// order typed in beside that: it would have to be kept in step with the
// references by hand, and quietly undo the point the moment it was not.
struct PH_API PhSceneDependency {
  std::string upstreamSceneId;
  std::string downstreamSceneId;
  PhSceneDependencyKind kind = PhSceneDependencyKind::CameraFeed;
  // What carries it: the camera component's id, the render texture's, or the
  // Scene Input's.
  std::string viaId;
  std::string viaName;
  // What the wire asks for.
  PhSceneWireSync sync = PhSceneWireSync::Auto;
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
    bool followDisplay = true;  // PhScene::followDisplay
    std::shared_ptr<const PhSceneObjectDirectory> directory;
    std::shared_ptr<PhScenePlayer> player; // null for one that is never played
    std::vector<std::string> plays;        // the scenes its timelines play
    double duration = 0.0; // of its longest timeline, in seconds; 0 for none
    // It plays, and all of its timelines that come to an end have.
    bool isOver = false;
  };

  // Posted by each scene's runtime, on its own thread.
  static void publishScene(SceneEntry entry);
  static void forgetScene(const std::string &sceneId);
  // What plays the scene for a timeline in another; null when it is not open.
  static std::shared_ptr<PhScenePlayer> playerOf(const std::string &sceneId);
  // Whether a timeline of `sceneId` plays `other`, through others or not.
  static bool plays(const std::string &sceneId, const std::string &other);
  // Whether what the scene plays has come to its end (SceneEntry::isOver), as
  // of when it last published.
  static bool isOver(const std::string &sceneId);
  // One of the scene's steps is done as far as other scenes go: everything
  // they can take from it -- its render textures, its cameras' feeds -- has
  // been submitted. The editor's views of it may still be drawing. What a
  // downstream scene waits for.
  static void stepped(const std::string &sceneId);

  static uint64_t stepCount(const std::string &sceneId);
  // When the scene last finished a step (PhHostClock::now), 0 if never.
  static int64_t lastStepTimeNs(const std::string &sceneId);
  // Wait until the scene has finished a step beyond `seen`, or `deadline`.
  // True when it has. A scene that is not on the board at all is not waited
  // for.
  static bool waitForStep(const std::string &sceneId, uint64_t seen,
                          std::chrono::steady_clock::time_point deadline);

  // An output handed a frame to its device: the end of what the scenes
  // drawing for outputs were doing for them, and the start of the time their
  // editor previews can have (see PhSceneRuntime::stepRuntime).
  static void presented();
  static uint64_t presentCount();
  // Wait until an output has presented beyond `seen`, or `deadline`.
  static bool waitForPresent(uint64_t seen,
                             std::chrono::steady_clock::time_point deadline);

  // A scene published a picture an output can show (a GPU frame): what the
  // outputs' presentation wakes on instead of looking every millisecond.
  static void framePublished();
  static uint64_t frameCount();
  // Wait until a frame beyond `seen` is published, `deadline`, or `stop`.
  static void waitForFrame(uint64_t seen,
                           std::chrono::steady_clock::time_point deadline,
                           std::stop_token stop);

  static std::vector<SceneEntry> scenes();
  // The scene's target rate as it last published it, 0 if unknown.
  static float targetFps(const std::string &sceneId);

  // Work out the dependencies from what the scenes last published. Main thread
  // only: it looks inside materials, and materials are edited there. Cheap when
  // nothing was published since the last call.
  static void refreshDependencies();
  static std::vector<PhSceneDependency> dependencies();
  // Who shows a picture of whom for a Scene Flow, as its director has it: no
  // reference says so. Replaces what was there; only the scenes, the kind, what
  // carries it and what is asked of it are looked at.
  static void setFlowEdges(std::vector<PhSceneDependency> edges);
  // The ones `sceneId` draws with.
  static std::vector<PhSceneDependency> upstreamsOf(const std::string &sceneId);

  // The scenes with an output, and the display each goes out on -- null for
  // an output with no display of its own to watch -- as the output server last
  // found them. Replaces what was there.
  static void setOutputScenes(
      std::map<std::string, std::shared_ptr<PhDisplayClock>> scenes);
  // Whether `sceneId`'s pictures reach an output: it has one, or a scene that
  // draws with them does, however many scenes down.
  static bool feedsOutput(const std::string &sceneId);
  // The display `sceneId` draws for: its own output's, or that of a scene
  // waiting for it, however many scenes down. Null when there is none, or the
  // scene is set not to follow one (PhScene::followDisplay).
  static std::shared_ptr<PhDisplayClock>
  displayClockOf(const std::string &sceneId);
};
