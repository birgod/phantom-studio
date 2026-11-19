#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhAnimationClipResource;
class PhImage;
class PhMesh3dResource;
class PhSceneContainer3dResource;

// Offscreen preview of a 3D scene container file (glb/gltf/fbx/obj): loads the
// file into a private container, instantiates its node hierarchy in a
// throwaway scene, frames the world bounds and renders on demand with an
// orbitable camera. Nothing is published to shared servers, so a session is
// safe on any single thread; GPU work locks PhSceneRuntime::gpuRenderMutex().
// Used by the thumbnail provider (one-shot) and the editor's property preview
// (interactive orbit).
class PH_API PhScene3dPreview {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene3dPreview();
  ~PhScene3dPreview();

  PhScene3dPreview(const PhScene3dPreview &) = delete;
  PhScene3dPreview &operator=(const PhScene3dPreview &) = delete;

  bool open(const std::string &sourcePath);
  // Preview a single mesh (e.g. a container subresource) on a neutral
  // material.
  bool openMesh(std::shared_ptr<PhMesh3dResource> mesh);
  // Preview a saved 3D scene (.scene): uses the scene's own camera when it has
  // one, otherwise frames the whole scene. Orbit is disabled with a scene
  // camera (the author's viewpoint is kept).
  bool openScene(const std::string &scenePath);
  // Preview `clip` on `container`'s model, whose nodes its tracks name by
  // path (the model the clip came with). The container's own resources are
  // drawn as they are and nothing is published. Posed at the clip's start;
  // framed on the model as it was bound, so a clip that walks off can leave
  // the frame.
  bool openAnimation(const PhSceneContainer3dResource &container,
                     std::shared_ptr<PhAnimationClipResource> clip);
  bool isOpen() const;
  void close();

  // Turn the camera around the framed center by these angles, radians (see
  // PhPreviewOrbit3d: nothing stops it at the poles). Starts at a 3/4 view,
  // where resetView() returns. A scene's own camera is not turned.
  void rotate(float yaw, float pitch);
  void resetView();

  // The opened clip's length, seconds; 0 when no clip is open.
  double animationDuration() const;
  // Pose the model `seconds` into the clip and bend its skins.
  void setAnimationTime(double seconds);

  // Render the current view into a size x size RGBA frame (null on failure).
  std::shared_ptr<PhImage> render(int size);
};
