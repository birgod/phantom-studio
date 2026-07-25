#include "PhWarp2d.hpp"
#include "PhMatrix.hpp"
#include "PhReflection.hpp"
#include <Eigen/Dense>

namespace {

// Homography mapping the unit square corners TL(0,0) TR(1,0) BR(1,1) BL(0,1)
// onto the four destination corners, solved by DLT with h22 fixed to 1.
PhMatrix3f homographyFromCorners(const PhVector2f &tl, const PhVector2f &tr,
                                 const PhVector2f &br, const PhVector2f &bl) {
  const float sx[4] = {0.0f, 1.0f, 1.0f, 0.0f};
  const float sy[4] = {0.0f, 0.0f, 1.0f, 1.0f};
  const PhVector2f dst[4] = {tl, tr, br, bl};

  Eigen::Matrix<float, 8, 8> a;
  Eigen::Matrix<float, 8, 1> b;
  for (int i = 0; i < 4; ++i) {
    const float dx = dst[i].x();
    const float dy = dst[i].y();
    a.row(2 * i) << sx[i], sy[i], 1, 0, 0, 0, -dx * sx[i], -dx * sy[i];
    a.row(2 * i + 1) << 0, 0, 0, sx[i], sy[i], 1, -dy * sx[i], -dy * sy[i];
    b(2 * i) = dx;
    b(2 * i + 1) = dy;
  }

  const Eigen::Matrix<float, 8, 1> h = a.fullPivLu().solve(b);
  PhMatrix3f m;
  m(0, 0) = h(0);
  m(0, 1) = h(1);
  m(0, 2) = h(2);
  m(1, 0) = h(3);
  m(1, 1) = h(4);
  m(1, 2) = h(5);
  m(2, 0) = h(6);
  m(2, 1) = h(7);
  m(2, 2) = 1.0f;
  return m;
}

} // namespace

PhWarp2d::PhWarp2d() { initIdentityGrid(); }

void PhWarp2d::initIdentityGrid() {
  _controlPoints.resize(static_cast<size_t>(_cols) * _rows);
  for (int r = 0; r < _rows; ++r) {
    const float v = (_rows == 1) ? 0.0f : static_cast<float>(r) / (_rows - 1);
    for (int c = 0; c < _cols; ++c) {
      const float u = (_cols == 1) ? 0.0f : static_cast<float>(c) / (_cols - 1);
      _controlPoints[index(c, r)] = PhVector2f(u, v);
    }
  }
}

void PhWarp2d::reset(int cols, int rows) {
  _cols = cols < 2 ? 2 : cols;
  _rows = rows < 2 ? 2 : rows;
  initIdentityGrid();
}

PhVector2f PhWarp2d::controlPoint(int col, int row) const {
  if (col < 0 || col >= _cols || row < 0 || row >= _rows)
    return PhVector2f(0.0f, 0.0f);
  return _controlPoints[index(col, row)];
}

void PhWarp2d::setControlPoint(int col, int row, const PhVector2f &p) {
  if (col < 0 || col >= _cols || row < 0 || row >= _rows)
    return;
  _controlPoints[index(col, row)] = p;
}

void PhWarp2d::setControlPoints(std::vector<PhVector2f> points) {
  _controlPoints = std::move(points);
}

void PhWarp2d::ensureConsistent() {
  if (_controlPoints.size() != static_cast<size_t>(_cols) * _rows)
    initIdentityGrid();
}

void PhWarp2d::setGridRaw(const PhVector2i &grid) {
  _cols = grid.x() < 2 ? 2 : grid.x();
  _rows = grid.y() < 2 ? 2 : grid.y();
}

PhVector2f PhWarp2d::evaluate(float u, float v) const {
  if (_controlPoints.size() != static_cast<size_t>(_cols) * _rows)
    return PhVector2f(u, v);

  if (_mode == PhWarpMode::Keystone) {
    const PhMatrix3f h = homographyFromCorners(
        controlPoint(0, 0), controlPoint(_cols - 1, 0),
        controlPoint(_cols - 1, _rows - 1), controlPoint(0, _rows - 1));
    return h * PhVector2f(u, v);
  }

  // Tensor-product spline: evaluate each row across u, then a column spline
  // across those results at v.
  std::vector<PhVector2f> colPoints(_rows);
  for (int r = 0; r < _rows; ++r) {
    PhSpline2f rowSpline;
    rowSpline.setInterpolation(_interp);
    for (int c = 0; c < _cols; ++c)
      rowSpline.addPoint(controlPoint(c, r));
    colPoints[r] = rowSpline.evaluate(u);
  }
  PhSpline2f colSpline;
  colSpline.setInterpolation(_interp);
  for (const auto &p : colPoints)
    colSpline.addPoint(p);
  return colSpline.evaluate(v);
}

void PhWarp2d::setGrid(int cols, int rows) {
  cols = cols < 2 ? 2 : cols;
  rows = rows < 2 ? 2 : rows;
  if (cols == _cols && rows == _rows)
    return;

  std::vector<PhVector2f> resampled(static_cast<size_t>(cols) * rows);
  for (int r = 0; r < rows; ++r) {
    const float v = static_cast<float>(r) / (rows - 1);
    for (int c = 0; c < cols; ++c) {
      const float u = static_cast<float>(c) / (cols - 1);
      resampled[r * cols + c] = evaluate(u, v);
    }
  }
  _cols = cols;
  _rows = rows;
  _controlPoints = std::move(resampled);
}

void PhWarp2d::setMode(PhWarpMode mode) {
  if (mode == _mode)
    return;
  if (mode == PhWarpMode::Keystone) {
    // Collapse to the four corners, preserving them.
    setGrid(2, 2);
  } else {
    // A free warp needs interior control points to be distinguishable from
    // keystone and for the spline interpolation to have any effect; promote a
    // bare 2x2 corner grid to a usable 3x3 (preserving the current shape).
    setGrid(_cols < 3 ? 3 : _cols, _rows < 3 ? 3 : _rows);
  }
  _mode = mode;
}

PhWarpMesh PhWarp2d::buildMesh() const {
  PhWarpMesh mesh;
  const int t = _tessellation < 1 ? 1 : _tessellation;
  const int nu = (_cols - 1) * t + 1;
  const int nv = (_rows - 1) * t + 1;
  if (nu < 2 || nv < 2)
    return mesh;

  mesh.positions.reserve(static_cast<size_t>(nu) * nv);
  mesh.uvs.reserve(static_cast<size_t>(nu) * nv);
  for (int iv = 0; iv < nv; ++iv) {
    const float v = static_cast<float>(iv) / (nv - 1);
    for (int iu = 0; iu < nu; ++iu) {
      const float u = static_cast<float>(iu) / (nu - 1);
      mesh.positions.push_back(evaluate(u, v));
      mesh.uvs.push_back(PhVector2f(u, v));
    }
  }

  mesh.indices.reserve(static_cast<size_t>(nu - 1) * (nv - 1) * 6);
  for (int iv = 0; iv < nv - 1; ++iv) {
    for (int iu = 0; iu < nu - 1; ++iu) {
      const uint32_t v00 = iv * nu + iu;
      const uint32_t v10 = v00 + 1;
      const uint32_t v01 = v00 + nu;
      const uint32_t v11 = v01 + 1;
      mesh.indices.push_back(v00);
      mesh.indices.push_back(v10);
      mesh.indices.push_back(v11);
      mesh.indices.push_back(v00);
      mesh.indices.push_back(v11);
      mesh.indices.push_back(v01);
    }
  }
  return mesh;
}

PH_REGISTRATION {
  PhEnum<PhWarpMode>("PhWarpMode")
      .module("Phantom.Scene2d")
      .value("Keystone", PhWarpMode::Keystone)
      .value("Warp", PhWarpMode::Warp);
}

PH_REGISTRATION {
  PhType<PhWarp2d>("PhWarp2d")
      .module("Phantom.Scene2d")
      .constructor<>()
      .property(
          "mode", [](const PhWarp2d &w) { return static_cast<int>(w.mode()); },
          [](PhWarp2d &w, int v) { w.setMode(static_cast<PhWarpMode>(v)); })
      .property_meta(PhMeta::Enum, "PhWarpMode")
      .property(
          "interpolation",
          [](const PhWarp2d &w) { return static_cast<int>(w.interpolation()); },
          [](PhWarp2d &w, int v) {
            w.setInterpolation(static_cast<PhSplineInterpolation>(v));
          })
      .property_meta(PhMeta::Enum, "PhSplineInterpolation")
      .property(
          "tessellation", [](const PhWarp2d &w) { return w.tessellation(); },
          [](PhWarp2d &w, int v) { w.setTessellation(v); })
      .property(
          "grid", [](const PhWarp2d &w) { return w.grid(); },
          [](PhWarp2d &w, const PhVector2i &v) { w.setGridRaw(v); })
      .property_meta(PhMeta::EditorVisible, false)
      .property("controlPoints", &PhWarp2d::getControlPoints,
                &PhWarp2d::setControlPoints)
      .property_meta(PhMeta::EditorVisible, false);
}
