#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include "PhWarp2d.hpp"
#include <memory>

class PhTexture;
class PhGpuCommandBuffer;

// Draws a source texture deformed by a PhWarp2d (keystone or spline warp).
// Mirrors the sprite renderer but uploads a dynamic warp mesh instead of a
// fixed unit quad; reuses the sprite shader (pos2 + uv2).
class PH_API PhWarpComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWarpComponent2d();
  ~PhWarpComponent2d() override;

  PhWarpComponent2d(const PhWarpComponent2d &) = delete;
  PhWarpComponent2d &operator=(const PhWarpComponent2d &) = delete;

  void setTexture(PhSharedRef<PhTexture> texture);
  PhSharedRef<PhTexture> getTexture() const;

  void setTint(const PhColor &tint);
  PhColor getTint() const;

  void setFlipHorizontal(bool flip);
  bool isFlipHorizontal() const;
  void setFlipVertical(bool flip);
  bool isFlipVertical() const;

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
  // properties (the warp object itself carries the data + serialization).
  PhWarpMode getWarpMode() const;
  PhSplineInterpolation getWarpInterpolation() const;
  int getGridColumns() const;
  int getGridRows() const;
  void setGridColumns(int cols);
  void setGridRows(int rows);
  int getTessellation() const;
  void setTessellation(int tessellation);

  void updateTextures() override;
  bool hasLiveContent() const override;
  void render2d(PhGpuCommandBuffer &commandBuffer,
                const PhMatrix4f &orthoProjection) override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

private:
  bool ensurePipeline();
  bool ensureDefaultTexture();
  bool rebuildMesh();
};
