#pragma once

#include "PhApi.hpp"
#include "PhImage.hpp"
#include "PhRect.hpp"
#include "PhVector.hpp"
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

class PhScene;
struct PhSceneRenderRequest;

// What to look at when capturing a live scene.
struct PhSceneCaptureRequest {
  // 3D: a camera, panoramic camera or projector (or the node holding one).
  // 2D: a canvas or output node, captured at its own resolution.
  // Empty: what the editor is showing.
  std::string viewId;
  // 3D free view, instead of an id: a perspective eye looking at a point.
  std::optional<PhVector3f> position;
  std::optional<PhVector3f> target;
  float fieldOfView = 60.0f; // vertical, degrees
  // 2D: the part of the world to show, instead of the editor's view.
  std::optional<PhRectf> region;
  int size = 768;        // longest side, px (a canvas keeps its own)
  bool overlays = false; // grid, gizmos, selection
};

struct PhSceneCaptureResult {
  std::shared_ptr<PhImage> image; // RGBA8
  std::string error;
  // How the picture was taken: the eye and lens for 3D, the world rectangle
  // (or the canvas) for 2D -- so what is in it can be matched to coordinates.
  nlohmann::json view;
};

// One picture of a live scene, drawn on request rather than as a viewport:
// nothing is registered with the runtime, and a free view or a projector's
// view renders through a camera that never joins the scene.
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
