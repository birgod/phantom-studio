#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhWarp2d.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <memory>

class PhShape2d;

// Contributes a deformed shape (keystone / spline warp) to the node's renderer.
// A PhShapeProvider2d: it builds a warp mesh from a PhWarp2d;
// PhRendererLayerComponent on the same node draws it with the node's texture
// (e.g. a media player), so a media source under a warp shows warped video.
// Editing flows through the warp mutators (used by the editor overlay).
class PH_API PhWarpLayerComponent : public PhLayerComponent,
                                    public PhShapeProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWarpLayerComponent();
  ~PhWarpLayerComponent() override;

  PhWarpLayerComponent(const PhWarpLayerComponent &) = delete;
  PhWarpLayerComponent &operator=(const PhWarpLayerComponent &) = delete;

  // The warp definition is a reflected value; editor edits flow through these.
  const PhWarp2d &warp() const;
  PhWarp2d getWarp() const;
  void setWarp(PhWarp2d warp);

  // Fine-grained mutators for the editor overlay (mark the mesh dirty).
  void setWarpMode(PhWarpMode mode);
  void setWarpGrid(int cols, int rows);
  void setWarpInterpolation(PhSplineInterpolation interp);
  void setControlPoint(int col, int row, const PhVector2f &p);

  // Flat accessors mirroring the warp's fields, exposed as inspector
  // properties.
  PhWarpMode getWarpMode() const;
  PhSplineInterpolation getWarpInterpolation() const;
  PhVector2i getGrid() const;
  void setGrid(const PhVector2i &grid);
  int getTessellation() const;
  void setTessellation(int tessellation);

  // PhShapeProvider2d: the warp mesh (rebuilt in onUpdateContent when dirty).
  const PhShape2d *shape() const override;

  void onUpdateContent() override;
  void onLoad() override;
  void onStart() override;
};
