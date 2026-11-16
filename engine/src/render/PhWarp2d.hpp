#pragma once

#include "math/PhSpline.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <vector>

// CPU geometry produced by a warp. Positions live in normalised local space
// [0,1]^2 (the same frame as the sprite unit quad); uvs are the undeformed
// (rest) coordinates used to sample the source texture.
struct PhWarpMesh {
  std::vector<PhVector2f> positions;
  std::vector<PhVector2f> uvs;
  std::vector<uint32_t> indices;

  bool empty() const { return indices.empty(); }
};

enum class PhWarpMode {
  Keystone, // 4-corner perspective (homography)
  Warp,     // free-form control grid interpolated by a spline surface
};

// Reusable image-warp definition: a control grid in normalised local space and
// the rule (keystone or spline surface) that turns it into a deformed mesh.
// Headless and reflection-serialisable; the renderer only consumes buildMesh().
class PH_API PhWarp2d {
public:
  PhWarp2d();

  PhWarpMode mode() const { return _mode; }
  // Converts the representation while preserving the current shape: Keystone
  // collapses to a 2x2 corner grid, Warp keeps the grid as spline controls.
  void setMode(PhWarpMode mode);

  int gridCols() const { return _cols; }
  int gridRows() const { return _rows; }
  // Grid resolution as a single (columns, rows) value.
  PhVector2i grid() const { return PhVector2i(_cols, _rows); }
  // Resamples the existing deformation onto a new grid resolution so the
  // visible shape is retained. Clamped to >= 2 on each axis.
  void setGrid(int cols, int rows);
  void setGrid(const PhVector2i &grid) { setGrid(grid.x(), grid.y()); }

  const std::vector<PhVector2f> &controlPoints() const {
    return _controlPoints;
  }
  std::vector<PhVector2f> getControlPoints() const { return _controlPoints; }
  // Raw restore used by serialization; does not resample.
  void setControlPoints(std::vector<PhVector2f> points);

  PhVector2f controlPoint(int col, int row) const;
  void setControlPoint(int col, int row, const PhVector2f &p);

  PhSplineInterpolation interpolation() const { return _interp; }
  void setInterpolation(PhSplineInterpolation interp) { _interp = interp; }

  int tessellation() const { return _tessellation; }
  void setTessellation(int t) { _tessellation = t < 1 ? 1 : t; }

  // Raw grid dimension restore for serialization (no resample).
  void setGridRaw(const PhVector2i &grid);

  // Resets to an identity grid covering the unit square at the given size.
  void reset(int cols = 2, int rows = 2);

  // Repairs a control grid whose point count no longer matches cols*rows
  // (e.g. legacy/partial deserialized data) by rebuilding a clean identity
  // grid at the current dimensions. No-op when already consistent.
  void ensureConsistent();

  // Evaluates the deformed position at rest coordinate (u,v) in [0,1]^2.
  PhVector2f evaluate(float u, float v) const;

  PhWarpMesh buildMesh() const;

private:
  int index(int col, int row) const { return row * _cols + col; }
  void initIdentityGrid();

  PhWarpMode _mode = PhWarpMode::Keystone;
  int _cols = 2;
  int _rows = 2;
  std::vector<PhVector2f> _controlPoints; // row-major, size _cols*_rows
  PhSplineInterpolation _interp = PhSplineInterpolation::CatmullRom;
  int _tessellation = 12;
};
