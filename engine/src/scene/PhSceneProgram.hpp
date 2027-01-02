#pragma once

#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhTransitionRenderer.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhTextureResource;

// A picture of an open scene: a canvas of it, or what a camera of it sees. Or
// what a Scene Flow has on that is itself a scene of a state.
struct PH_API PhScenePicture {
  std::string sceneId;
  std::string canvasId; // the node's
  std::string cameraId; // the component's
  std::string label;    // "Scene / Canvas"
  std::string flowId;   // of the flow, and then it has neither of them

  bool isEmpty() const {
    return canvasId.empty() && cameraId.empty() && flowId.empty();
  }
  // Whatever it is called.
  bool isSame(const PhScenePicture &other) const {
    return sceneId == other.sceneId && canvasId == other.canvasId &&
           cameraId == other.cameraId && flowId == other.flowId;
  }
  bool operator==(const PhScenePicture &) const = default;
};

// How one state of a Scene Flow gives way to another, to the eye and the ear.
struct PH_API PhSceneChange {
  PhTransitionLook look{.kind = PhTransition::Cut}; // but for its picture
  std::shared_ptr<PhTextureResource> pattern;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  double duration = 1.0;
  // Seconds the sound takes, where that is not as long as the picture.
  std::optional<double> soundDuration;

  double pictureSeconds() const {
    return look.kind == PhTransition::Cut ? 0.0 : duration;
  }
  double soundSeconds() const {
    return soundDuration.value_or(pictureSeconds());
  }

  bool operator==(const PhSceneChange &) const = default;
};

// What a Scene Flow shows. Whoever asks for it is told of no flow within it,
// but of what that one shows.
struct PH_API PhProgram {
  PhScenePicture on;     // of the state that is on
  PhScenePicture before; // of the one it takes over from, while it does
  PhScenePicture next;   // of the one that is made ready
  PhSceneChange change;
  // When `on` began to take over (PhShowClock::now).
  int64_t beginNs = 0;

  // 0 to 1, before easing: how far `on` has taken over at `nowNs`.
  double progress(int64_t nowNs) const;
};

/**
 * @brief Somebody who shows what a Scene Flow has on
 *
 * A Program layer (PhProgramLayerComponent) has one. It asks once a step what
 * there is to show, which is also how the flow knows that somebody looks, and
 * says which pictures it has in hand: a state takes over once everybody who
 * looks has its picture, not with a frame of nothing.
 */
class PH_API PhProgramViewer {
public:
  // `sceneId` is the scene it shows it in.
  explicit PhProgramViewer(std::string sceneId);
  ~PhProgramViewer();
  PhProgramViewer(const PhProgramViewer &) = delete;
  PhProgramViewer &operator=(const PhProgramViewer &) = delete;

  // Of the flow with this asset, or of the one that began first. Nothing while
  // it does not play. One that only looks ahead (`isPreview`) is waited for as
  // the others are, and is nobody the flow is shown by.
  std::optional<PhProgram> look(const std::string &flowAsset,
                                bool isPreview = false);
  void setInHand(std::vector<PhScenePicture> pictures);
};

/**
 * @brief What the Scene Flows that play show
 *
 * Said by the director (PhSceneDirector), on the engine's thread, and read by
 * whoever shows it on a scene's. ⚠️ Not asked of the director, and nothing is
 * called under its lock, for the reasons of PhCameraFeed::publishCameras.
 */
class PH_API PhSceneProgram {
public:
  // `flowAsset` is empty for a flow that is no asset.
  static void publish(const std::string &flowId, const std::string &flowAsset,
                      PhProgram program);
  static void forget(const std::string &flowId);
  static void forgetAll();

  // Of the one that began first for an empty id.
  static std::optional<PhProgram> find(const std::string &flowId);

  // The scenes of those who look at the flow now: who did within a second.
  static std::vector<std::string> viewersOf(const std::string &flowId);
  // Whether all who look have this picture in hand; what a flow within it has,
  // whether they look at that one.
  static bool isInHand(const std::string &flowId,
                       const PhScenePicture &picture);
};
