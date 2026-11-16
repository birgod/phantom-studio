#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <memory>

/**
 * @brief An orthographic view of a 2D scene, from its node
 *
 * Sees `size` world units above and below its node (half the height, as
 * Unity's orthographicSize), at the shape of its `resolution`. The node's
 * position and rotation place it; its scale does not change what it sees.
 *
 * Pixels are the picture's: x right, y down, (0, 0) the top-left corner --
 * what a detector given the camera's picture answers in.
 */
class PH_API PhCameraComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraComponent2d();
  ~PhCameraComponent2d() override;

  float getSize() const;
  void setSize(float size);
  PhVector2i getResolution() const;
  void setResolution(const PhVector2i &resolution);
  PhColor getBackgroundColor() const;
  void setBackgroundColor(const PhColor &color);

  // Width over height of the picture.
  float aspect() const;
  // Half the width and height of what it sees, in world units.
  PhVector2f halfExtents() const;

  // World -> the camera's frame, and that frame -> clip.
  PhMatrix4f getViewMatrix() const;
  PhMatrix4f getProjectionMatrix() const;
  PhMatrix4f getViewProjectionMatrix() const;
  // For a picture of another shape: the middle of the frame, cut to that
  // shape -- never more than the camera sees (a layer showing it filled).
  PhMatrix4f getViewProjectionMatrix(float pictureAspect) const;

  // Between the world and the picture's pixels.
  PhVector2f worldToPixel(const PhVector2f &world) const;
  PhVector2f pixelToWorld(const PhVector2f &pixel) const;
  // A point 0..1 across a picture of another shape (from its top-left): the
  // middle of the frame cut to that shape, as getViewProjectionMatrix(aspect)
  // draws it. ⚠️ Not by inverting that matrix: its depth row is zero.
  PhVector2f pictureToWorld(const PhVector2f &uv, float pictureAspect) const;

  void drawGizmo(const PhGizmo2dContext &context) override;
};
