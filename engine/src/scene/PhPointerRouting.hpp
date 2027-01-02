#pragma once

#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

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
  enum class Phase : uint8_t { Move, Press, Release, Scroll, Cancel };
  Phase phase = Phase::Move;
  // The device (one mouse, one finger) the press and its release belong to.
  int pointer = 0;
  // 0 left, 1 middle, 2 right (PhMouseButton).
  int button = 0;
  // Scroll: how far the wheel turned, in notches (+y away from the user).
  PhVector2f scroll{0.0f, 0.0f};
  // Through a camera: the component's id, the point 0..1 across its picture
  // from the top-left, and the picture's width over height (a layer filled by
  // the camera shows the middle of its frame, cut to that shape).
  std::string cameraId;
  PhVector2f uv{0.0f, 0.0f};
  float aspect = 1.0f;
  // On a layer of the composite itself, one that takes the pointer
  // (PhLayerComponent::takesPointer): `uv` is then 0..1 across the layer.
  std::string layerId;
  // Or the editor's view of the scene: its pixel, from the top-left.
  bool viewPixel = false;
  PhVector2f pixel{0.0f, 0.0f};
};

// What a layer that takes the pointer is told (PhLayerComponent::onPointer).
// What pressed it is told to it until its release, wherever it goes.
struct PH_API PhLayerPointer {
  PhScenePointer::Phase phase = PhScenePointer::Phase::Move;
  int pointer = 0;
  int button = 0;
  PhVector2f at{0.0f, 0.0f}; // in the layer's pixels from its top-left, y down
  PhVector2f size{1.0f, 1.0f}; // of the layer
  PhVector2f scroll{0.0f, 0.0f};
};

// x' = a x + b y + c, y' = d x + e y + f.
struct PH_API PhPointerAffine {
  float m[6] = {1, 0, 0, 0, 1, 0};
  PhVector2f apply(float x, float y) const {
    return {m[0] * x + m[1] * y + m[2], m[3] * x + m[4] * y + m[5]};
  }
  // This after `first`.
  PhPointerAffine after(const PhPointerAffine &first) const;
};

// Where a texture is on a layer, as a texture provider draws it there
// (PhTextureProvider2d): its letterbox, its crop, its flips.
struct PH_API PhPointerPicture {
  PhRectf content{PhVector2f(0.0f, 0.0f), PhVector2f(1.0f, 1.0f)};
  PhRectf source{PhVector2f(0.0f, 0.0f), PhVector2f(1.0f, 1.0f)};
  bool flipHorizontal = false;
  bool flipVertical = false;

  // A point 0..1 across the layer -> 0..1 across the texture.
  PhPointerAffine layerToTexture() const;
  bool shows(const PhVector2f &layerUv) const;
};

// One layer that takes the pointer -- to a camera's scene, or for itself -- of
// this canvas, or of a canvas this one shows (through as many as it shows).
struct PH_API PhPointerRoute {
  std::string sceneId;    // the camera's scene, or the layer's own
  std::string cameraId;   // the camera component
  std::string layerId;    // or the layer, when it is for itself
  bool takesText = false; // which a text is typed into
  // Where in it, 0..1 across the layer; nowhere in particular is all of it.
  std::vector<PhRectf> textPlaces;
  // This canvas's pixel (from the top-left) -> 0..1 across the layer.
  PhPointerAffine toLayer;
  PhPointerPicture picture;
  float aspect = 1.0f;
  // It is open over the rest (PhLayerComponent::isOpen): anywhere on its canvas
  // is for it.
  bool anywhere = false;
  // The layers showing the canvas it is on, outermost first: the point must
  // be on each one's picture too.
  struct Clip {
    PhPointerAffine toLayer;
    PhPointerPicture picture;
  };
  std::vector<Clip> clips;

  // This canvas's pixel at a point 0..1 across the layer.
  PhVector2f canvasPixel(float u, float v) const;
  // The point 0..1 across the camera's picture, inside it or not.
  PhVector2f pictureUv(float x, float y) const;
  bool contains(float x, float y) const;
  // Whether a press there, 0..1 across the layer, asks for the keyboard.
  bool takesTextAt(const PhVector2f &uv) const;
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
  // As they were last published, for a layer of another scene showing that
  // canvas to lead on to them.
  static std::vector<PhPointerRoute> of(const std::string &sceneId,
                                        const std::string &canvasId);
  // The topmost route whose picture is under the canvas pixel.
  static std::optional<PhPointerRoute> resolve(const std::string &sceneId,
                                               const std::string &canvasId,
                                               float x, float y);
};

/**
 * @brief Takes the pointer records of the input server to the scenes
 *
 * View input on an output window names its canvas ("<scene>/<canvas>"); on an
 * editor view that took the input, its scene. A press goes to what is under
 * it and holds on to it -- the route it was pressed through -- until its
 * release; moving from one scene's picture to
 * another's, or off them, tells the one left a Cancel. Each finger on a touch
 * screen is a pointer of its own, and gone once it is lifted.
 *
 * A text field pressed in an output window gets the keyboard, and with it what
 * is typed there (PhInputServer::startText), until Enter or Escape, or a press
 * on nothing or on another field. Other controls can be worked meanwhile: a
 * panel may have more than one person at it.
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
