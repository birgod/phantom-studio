#pragma once

#include "PhApi.hpp"
#include "PhRect.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A pointer (a mouse, a touch) pressed on a picture -- an output window, a
// view -- and taken to the scene the picture is of. The output server says
// which canvas pixel the window's point is (PhOutputServer::locateWindowPoint);
// the composite says which layer is on top there and which camera it shows
// (the routes it publishes); the camera's scene says what it hit
// (PhScene::pointer).

// What a scene is told: where in a camera's picture, or in the editor's own
// view of it.
struct PH_API PhScenePointer {
  enum class Phase : uint8_t { Move, Press, Release, Cancel };
  Phase phase = Phase::Move;
  // The device (one mouse, one finger) the press and its release belong to.
  int pointer = 0;
  // 0 left, 1 middle, 2 right (PhMouseButton).
  int button = 0;
  // Through a camera: the component's id, the point 0..1 across its picture
  // from the top-left, and the picture's width over height (a layer filled by
  // the camera shows the middle of its frame, cut to that shape).
  std::string cameraId;
  PhVector2f uv{0.0f, 0.0f};
  float aspect = 1.0f;
  // Or the editor's view of the scene: its pixel, from the top-left.
  bool viewPixel = false;
  PhVector2f pixel{0.0f, 0.0f};
};

// One layer of a canvas that takes the pointer to a camera's scene.
struct PH_API PhPointerRoute {
  std::string sceneId;  // the camera's scene
  std::string cameraId; // the camera component
  // Canvas pixel (from the top-left) -> 0..1 across the layer (from its
  // top-left): u = m[0] x + m[1] y + m[2], v = m[3] x + m[4] y + m[5].
  float m[6] = {1, 0, 0, 0, 1, 0};
  // Where the picture is in the layer (a letterbox when fitted), 0..1.
  PhRectf content{PhVector2f(0.0f, 0.0f), PhVector2f(1.0f, 1.0f)};
  float aspect = 1.0f;

  // The point 0..1 across the picture, inside it or not.
  PhVector2f pictureUv(float x, float y) const;
  bool contains(float x, float y) const;
};

/**
 * @brief Where the canvases of composites take a pointer
 *
 * Each composite publishes its canvases' routes after every step, from its own
 * thread; a pointer is resolved against the last published ones from any
 * thread -- at most a step old, and never waiting for the composite.
 */
class PH_API PhPointerRoutes {
public:
  // The routes of one canvas, the topmost layer first.
  static void publish(const std::string &sceneId, const std::string &canvasId,
                      std::vector<PhPointerRoute> routes);
  static void forgetScene(const std::string &sceneId);
  // The topmost route whose picture is under the canvas pixel.
  static std::optional<PhPointerRoute> resolve(const std::string &sceneId,
                                               const std::string &canvasId,
                                               float x, float y);
  // The route of this camera on this canvas, wherever the point is: a pressed
  // pointer stays with what it pressed.
  static std::optional<PhPointerRoute> routeTo(const std::string &sceneId,
                                               const std::string &canvasId,
                                               const std::string &cameraId);
};

/**
 * @brief Takes the pointer records of the input server to the scenes
 *
 * View input on an output window names its canvas ("<scene>/<canvas>"); on an
 * editor view that took the input, its scene. A press goes to what is under
 * it and holds on to it until its release; moving from one scene's picture to
 * another's, or off them, tells the one left a Cancel.
 */
class PH_API PhPointerRouter {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointerRouter();
  ~PhPointerRouter();
  // Reads what the input server took since the last call and posts each
  // pointer to its scene's runtime. Main thread.
  void update();
};
