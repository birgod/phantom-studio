#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhToneMapping.hpp"

#include <memory>

class PhImage;
class PhMaterial3dResource;

// What the material is shown on. The sphere reads the material under every
// angle of light at once; the plane faces the camera and shows a texture the
// way it was painted.
enum class PhMaterialPreviewShape {
  Sphere,
  Box,
  Plane,
  Cylinder,
  Torus,
  Capsule,
};

// Offscreen material ball: renders a material on a preview shape with the
// default preview lighting (a headlight, so it stays lit from wherever the
// view is turned). The scene/camera/renderer are built once and reused; only
// the material slot changes per render. Must run on the thread that owns the
// material (the editor main thread for shared resources); GPU work locks
// PhSceneRuntime::gpuRenderMutex().
class PH_API PhMaterial3dPreview {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaterial3dPreview();
  ~PhMaterial3dPreview();

  PhMaterial3dPreview(const PhMaterial3dPreview &) = delete;
  PhMaterial3dPreview &operator=(const PhMaterial3dPreview &) = delete;

  // Defaults to the sphere. The view is kept across a change of shape.
  void setShape(PhMaterialPreviewShape shape);
  PhMaterialPreviewShape shape() const;

  // Rather a picture than a thing: the plane, facing the camera and filling the
  // frame. For what is no material but numbers to look at.
  void setFlat(bool flat);
  // The renderer's own unless said otherwise.
  void setToneMapping(PhToneMapping mode);

  // Turn the camera around the shape, radians (PhPreviewOrbit3d).
  void rotate(float yaw, float pitch);
  void resetView();

  // Render into a size x size RGBA frame (null on failure).
  std::shared_ptr<PhImage>
  render(const std::shared_ptr<PhMaterial3dResource> &material, int size);
};
