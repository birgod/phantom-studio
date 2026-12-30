#pragma once

#include "core/PhImage.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhScene;
struct PhSceneRenderRequest;

// What to look at when capturing a live scene.
struct PhSceneCaptureRequest {
  // The scene. SceneServer.capture finds it from viewId when this is empty.
  std::string sceneId;
  // 3D: a camera, panoramic or UV camera or projector (or the node holding
  // one).
  // 2D: a canvas node, captured at its own resolution; in a free 2D scene
  // (PhScene2d), a camera (or the node holding one), at its shape.
  // Empty: what the editor is showing.
  std::string viewId;
  // 3D free view, instead of an id: a perspective eye at `position` looking at
  // `target`. Taken when the two differ.
  PhVector3f position = PhVector3f::Zero();
  PhVector3f target = PhVector3f::Zero();
  float fieldOfView = 60.0f; // vertical, degrees
  // 2D: the part of the world to show. One with no area is the editor's view.
  PhRectf region;
  int size = 768;        // longest side, px (a canvas keeps its own)
  bool overlays = false; // grid, gizmos, selection

  bool isFreeView() const { return position != target; }
};

// The picture, and how it was taken -- so what is in it can be matched to
// coordinates.
struct PhSceneCaptureResult {
  std::shared_ptr<PhImage> image; // RGBA8
  std::string error;
  // "editor", "free", "region", or the id looked through.
  std::string source;
  // 3D: "perspective", "orthographic", "panoramic" or "uv", and the eye in
  // world space.
  std::string projection;
  PhVector3f position = PhVector3f::Zero();
  PhVector3f forward = PhVector3f::Zero();
  PhVector3f up = PhVector3f::Zero();
  float fieldOfView = 0.0f;
  float aspect = 0.0f;
  PhVector2f lensShift = PhVector2f::Zero();
  float pixelAspect = 1.0f;
  // 2D: the world rectangle shown. +y is up: the image's top row is at
  // region.y + region.height.
  PhRectf region;
  // 2D: the canvas captured, by name.
  std::string canvas;
};

// One picture of a live scene, drawn on request rather than as a viewport:
// nothing is registered with the runtime, and a free view or a projector's
// view renders through a camera that never joins the scene. A 3D picture has
// all that builds up over several (PhScene3dRenderer::setStandsAlone).
//
// Call on the scene's runtime thread (PhSceneRuntime::runTaskSync).
class PH_API PhSceneCapture {
public:
  // `editorViews` are the runtime's render requests, which say what the editor
  // shows when the request names nothing.
  static PhSceneCaptureResult
  capture(PhScene &scene, const PhSceneCaptureRequest &request,
          const std::vector<PhSceneRenderRequest> &editorViews);
};
