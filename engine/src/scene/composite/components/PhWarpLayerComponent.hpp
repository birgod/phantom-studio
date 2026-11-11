#pragma once

#include "PhApi.hpp"
#include "PhLayerComponent.hpp"
#include "PhRef.hpp"
#include "PhShapeProvider2d.hpp"
#include "PhWarp2d.hpp"
#include <memory>

class PhShape2d;
class PhStructuredLightResource;

// What a warp fitted to a scan makes the picture right from.
//   CameraView  where the camera was: the picture fills a part of what it saw
//   ModelUv     everywhere: the picture lies on the model by its texture
enum class PhWarpScanFit : uint8_t { CameraView, ModelUv };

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

  // What a scan of this projector said, for fitting to (Fit Warp To Scan).
  PhRef<PhStructuredLightResource> getStructuredLight() const;
  void setStructuredLight(PhRef<PhStructuredLightResource> scanner);
  // Which part of the camera's picture this picture should fill: x, y, width,
  // height in its pixels. Empty is all that the scan found.
  PhVector4f getScanRegion() const;
  void setScanRegion(const PhVector4f &region);

  PhWarpScanFit getScanFit() const;
  void setScanFit(PhWarpScanFit fit);

  // PhShapeProvider2d: the warp mesh (rebuilt in onUpdateContent when dirty).
  const PhShape2d *shape() const override;

  void onUpdateContent() override;
  void onLoad() override;
  void onStart() override;
};
