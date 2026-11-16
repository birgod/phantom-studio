#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;
class PhMesh3dResource;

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
  bool isOpen() const;
  void close();

  // Turn the camera around the framed center by these angles, radians (see
  // PhPreviewOrbit3d: nothing stops it at the poles). Starts at a 3/4 view,
  // where resetView() returns. A scene's own camera is not turned.
  void rotate(float yaw, float pitch);
  void resetView();

  // Render the current view into a size x size RGBA frame (null on failure).
  std::shared_ptr<PhImage> render(int size);
};
