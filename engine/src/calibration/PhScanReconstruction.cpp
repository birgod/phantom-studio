#include "calibration/PhScanReconstruction.hpp"

#include "core/PhMesh3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <Eigen/Dense>

namespace {

using Mat3 = Eigen::Matrix3d;
using Vec2 = Eigen::Vector2d;
using Vec3 = Eigen::Vector3d;

Vec3 toVec(const PhVector3f &p) { return Vec3(p.x(), p.y(), p.z()); }

PhVector3f toPh(const Vec3 &p) {
  return PhVector3f(static_cast<float>(p.x()), static_cast<float>(p.y()),
                    static_cast<float>(p.z()));
}

Vec2 projected(const PhCameraIntrinsics &lens, const Vec3 &p) {
  const PhVector2f pixel = lens.project(toPh(p));
  return Vec2(pixel.x(), pixel.y());
}

// The camera and projector rays of one place, and what each saw.
struct Pair {
  const PhCameraIntrinsics &camera;
  const PhCameraIntrinsics &projector;
  Mat3 R;
  Vec3 t;
  Vec2 cameraPixel;
  Vec2 projectorPixel;

  Eigen::Vector4d residual(const Vec3 &x) const {
    Eigen::Vector4d r;
    r.head<2>() = projected(camera, x) - cameraPixel;
    r.tail<2>() = projected(projector, R * x + t) - projectorPixel;
    return r;
  }
  double worst(const Vec3 &x) const {
    const Eigen::Vector4d r = residual(x);
    return std::max(r.head<2>().norm(), r.tail<2>().norm());
  }
};

} // namespace

bool phTriangulate(const PhCameraIntrinsics &camera,
                   const PhCameraIntrinsics &projector,
                   const PhMatrix4f &projectorFromCamera,
                   const PhVector2f &cameraPixel,
                   const PhVector2f &projectorPixel, PhVector3f &point,
                   float &error) {
  const Eigen::Matrix4d pose = projectorFromCamera.toEigen().cast<double>();
  const Pair pair{camera,
                  projector,
                  pose.topLeftCorner<3, 3>(),
                  pose.topRightCorner<3, 1>(),
                  Vec2(cameraPixel.x(), cameraPixel.y()),
                  Vec2(projectorPixel.x(), projectorPixel.y())};

  // Where the two rays come nearest: the midpoint, to start from.
  const Vec3 alongCamera =
      toVec(camera.deproject(cameraPixel.x(), cameraPixel.y(), 1.0f));
  const Vec3 projectorCentre = -pair.R.transpose() * pair.t;
  const Vec3 alongProjector =
      pair.R.transpose() *
      toVec(projector.deproject(projectorPixel.x(), projectorPixel.y(), 1.0f));
  const double a = alongCamera.dot(alongCamera);
  const double b = alongCamera.dot(alongProjector);
  const double c = alongProjector.dot(alongProjector);
  const double d = alongCamera.dot(projectorCentre);
  const double e = alongProjector.dot(projectorCentre);
  const double denominator = a * c - b * b;
  if (denominator <= 1e-12 * a * c)
    return false;
  const double s = (d * c - b * e) / denominator;
  const double u = (b * d - a * e) / denominator;
  if (s <= 0.0 || u <= 0.0)
    return false;
  Vec3 x = 0.5 * (s * alongCamera + projectorCentre + u * alongProjector);

  // Then where it lands nearest to what both saw, in pixels: the midpoint
  // favours whichever is further away.
  double current = pair.residual(x).squaredNorm();
  for (int iteration = 0; iteration < 4; ++iteration) {
    Eigen::Matrix<double, 4, 3> J;
    const double step = 1e-4 * std::max(x.norm(), 1e-3);
    const Eigen::Vector4d here = pair.residual(x);
    for (int k = 0; k < 3; ++k) {
      Vec3 moved = x;
      moved(k) += step;
      J.col(k) = (pair.residual(moved) - here) / step;
    }
    const Vec3 delta = (J.transpose() * J).ldlt().solve(J.transpose() * here);
    const Vec3 next = x - delta;
    const double nextCost = pair.residual(next).squaredNorm();
    if (!std::isfinite(nextCost) || nextCost >= current)
      break;
    x = next;
    current = nextCost;
  }
  if (x.z() <= 0.0 || (pair.R * x + pair.t).z() <= 0.0)
    return false;
  point = toPh(x);
  error = static_cast<float>(pair.worst(x));
  return std::isfinite(error);
}

PhScanSurface phReconstructScan(const PhProjectionSamples &samples,
                                const PhCameraIntrinsics &camera,
                                const PhCameraIntrinsics &projector,
                                const PhMatrix4f &projectorFromCamera,
                                const PhScanSurfaceOptions &options) {
  PhScanSurface surface;
  if (!samples.isValid()) {
    surface.error = "there is no scan";
    return surface;
  }
  if (!camera.isValid() || !projector.isValid()) {
    surface.error = "the camera's or the projector's lens is not known";
    return surface;
  }
  // Lenses as they are for this scan's pictures.
  const PhCameraIntrinsics cameraLens =
      camera.width == samples.width && camera.height == samples.height
          ? camera
          : camera.filling(samples.width, samples.height);
  const PhCameraIntrinsics projectorLens =
      projector.width == samples.projectorWidth &&
              projector.height == samples.projectorHeight
          ? projector
          : projector.resized(samples.projectorWidth, samples.projectorHeight);

  surface.columns = samples.columns();
  surface.rows = samples.rows();
  surface.spacing = samples.spacing;
  surface.cameraWidth = samples.width;
  surface.cameraHeight = samples.height;
  const size_t count = static_cast<size_t>(surface.columns) * surface.rows;
  surface.points.assign(count, PhVector3f::Zero());
  surface.known.assign(count, 0);

  double sum = 0.0;
  for (int row = 0; row < surface.rows; ++row)
    for (int column = 0; column < surface.columns; ++column) {
      const size_t i = static_cast<size_t>(row) * surface.columns + column;
      const float *value = samples.values.data() + i * 2;
      if (value[0] < 0.0f)
        continue;
      PhVector3f point;
      float error = 0.0f;
      if (!phTriangulate(
              cameraLens, projectorLens, projectorFromCamera,
              PhVector2f(static_cast<float>(column * samples.spacing),
                         static_cast<float>(row * samples.spacing)),
              PhVector2f(value[0], value[1]), point, error) ||
          error > options.tolerance) {
        ++surface.refused;
        continue;
      }
      surface.points[i] = point;
      surface.known[i] = 1;
      ++surface.triangulated;
      sum += static_cast<double>(error) * error;
    }
  if (surface.triangulated == 0) {
    surface.error =
        surface.refused > 0
            ? "no place the scan read agrees with the calibration: is it of "
              "this camera and this projector?"
            : "the scan read nothing";
    return surface;
  }
  surface.rms = std::sqrt(sum / static_cast<double>(surface.triangulated));
  return surface;
}

PhProjectionSamples phCrossScans(const PhProjectionSamples &first,
                                 const PhProjectionSamples &second) {
  PhProjectionSamples crossed;
  if (!first.isValid() || !second.isValid() ||
      first.projectorWidth != second.projectorWidth ||
      first.projectorHeight != second.projectorHeight ||
      first.left != second.left || first.top != second.top)
    return crossed;
  crossed = first;
  crossed.projectorWidth = second.width;
  crossed.projectorHeight = second.height;
  std::fill(crossed.values.begin(), crossed.values.end(), -1.0f);

  // The second's nodes in pairs of triangles, laid out by the projector pixel
  // each corner saw: a projector pixel falls in one of them, and where it falls
  // says where between the corners' camera pixels it was seen.
  const int columns = second.columns();
  const int rows = second.rows();
  const auto projectorOf = [&](int column, int row) {
    const float *value = second.values.data() +
                         (static_cast<size_t>(row) * columns + column) * 2;
    return Eigen::Vector2d(value[0], value[1]);
  };
  const auto known = [&](int column, int row) {
    return second.values[(static_cast<size_t>(row) * columns + column) * 2] >=
           0.0f;
  };
  // Between nodes, the second's camera pixel is taken as moving evenly with
  // the projector's: true across a face (to a hundredth of a pixel at this
  // spacing), and false across a fold -- two walls meeting, the edge of a box
  // -- or a step to something behind. There, the projector pixels the nodes saw
  // stop moving on evenly, and the triangles that hold such a node are not
  // trusted. What they would say is wrong along the very line the geometry
  // cannot see across, so nothing later would notice.
  constexpr double kBend = 0.08;
  std::vector<uint8_t> folded(static_cast<size_t>(columns) * rows, 0);
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column < columns; ++column) {
      if (!known(column, row))
        continue;
      const Eigen::Vector2d here = projectorOf(column, row);
      for (const auto &[dc, dr] : {std::pair(1, 0), std::pair(0, 1)}) {
        const int c0 = column - dc, r0 = row - dr;
        const int c1 = column + dc, r1 = row + dr;
        if (c0 < 0 || r0 < 0 || c1 >= columns || r1 >= rows || !known(c0, r0) ||
            !known(c1, r1))
          continue;
        const Eigen::Vector2d before = here - projectorOf(c0, r0);
        const Eigen::Vector2d after = projectorOf(c1, r1) - here;
        if ((after - before).norm() >
            kBend * std::max(before.norm(), after.norm()))
          folded[static_cast<size_t>(row) * columns + column] = 1;
      }
    }
  const auto isFolded = [&](int column, int row) {
    return folded[static_cast<size_t>(row) * columns + column] != 0;
  };

  struct Triangle {
    std::array<Eigen::Vector2d, 3> projector;
    std::array<Eigen::Vector2d, 3> camera;
  };
  std::vector<Triangle> triangles;
  std::vector<double> turns; // which way round each goes, in the projector
  std::vector<double> edges;
  const auto add = [&](int c0, int r0, int c1, int r1, int c2, int r2) {
    if (!known(c0, r0) || !known(c1, r1) || !known(c2, r2))
      return;
    if (isFolded(c0, r0) || isFolded(c1, r1) || isFolded(c2, r2))
      return;
    Triangle t;
    const std::array<std::pair<int, int>, 3> corners = {
        {{c0, r0}, {c1, r1}, {c2, r2}}};
    for (int k = 0; k < 3; ++k) {
      t.projector[k] = projectorOf(corners[k].first, corners[k].second);
      t.camera[k] = Eigen::Vector2d(corners[k].first * second.spacing,
                                    corners[k].second * second.spacing);
    }
    const Eigen::Vector2d e1 = t.projector[1] - t.projector[0];
    const Eigen::Vector2d e2 = t.projector[2] - t.projector[0];
    turns.push_back(e1.x() * e2.y() - e1.y() * e2.x());
    edges.push_back(e1.norm());
    triangles.push_back(t);
  };
  for (int row = 0; row + 1 < rows; ++row)
    for (int column = 0; column + 1 < columns; ++column) {
      add(column, row, column + 1, row, column, row + 1);
      add(column + 1, row, column + 1, row + 1, column, row + 1);
    }
  if (triangles.empty())
    return {};
  // Where the second sees round the back of something, the projector's picture
  // folds over: those go round the other way from all the rest.
  size_t clockwise = 0;
  for (double turn : turns)
    clockwise += turn > 0.0 ? 1 : 0;
  const bool mostlyClockwise = clockwise * 2 > turns.size();
  std::vector<double> sorted = edges;
  std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2,
                   sorted.end());
  const double longest = 8.0 * std::max(sorted[sorted.size() / 2], 1e-3);

  constexpr double kCell = 32.0;
  const int across =
      static_cast<int>(std::ceil(second.projectorWidth / kCell)) + 1;
  const int down =
      static_cast<int>(std::ceil(second.projectorHeight / kCell)) + 1;
  std::vector<std::vector<uint32_t>> cells(static_cast<size_t>(across) * down);
  for (size_t i = 0; i < triangles.size(); ++i) {
    const auto &p = triangles[i].projector;
    if ((turns[i] > 0.0) != mostlyClockwise || (p[1] - p[0]).norm() > longest ||
        (p[2] - p[1]).norm() > longest || (p[0] - p[2]).norm() > longest)
      continue;
    const Eigen::Vector2d low = p[0].cwiseMin(p[1]).cwiseMin(p[2]);
    const Eigen::Vector2d high = p[0].cwiseMax(p[1]).cwiseMax(p[2]);
    const int x0 = std::clamp(static_cast<int>(low.x() / kCell), 0, across - 1);
    const int x1 =
        std::clamp(static_cast<int>(high.x() / kCell), 0, across - 1);
    const int y0 = std::clamp(static_cast<int>(low.y() / kCell), 0, down - 1);
    const int y1 = std::clamp(static_cast<int>(high.y() / kCell), 0, down - 1);
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x)
        cells[static_cast<size_t>(y) * across + x].push_back(
            static_cast<uint32_t>(i));
  }

  for (size_t i = 0; i < crossed.values.size(); i += 2) {
    const Eigen::Vector2d at(first.values[i], first.values[i + 1]);
    if (at.x() < 0.0)
      continue;
    const int x = std::clamp(static_cast<int>(at.x() / kCell), 0, across - 1);
    const int y = std::clamp(static_cast<int>(at.y() / kCell), 0, down - 1);
    for (uint32_t index : cells[static_cast<size_t>(y) * across + x]) {
      const Triangle &t = triangles[index];
      const Eigen::Vector2d e1 = t.projector[1] - t.projector[0];
      const Eigen::Vector2d e2 = t.projector[2] - t.projector[0];
      const double area = e1.x() * e2.y() - e1.y() * e2.x();
      if (std::abs(area) < 1e-9)
        continue;
      const Eigen::Vector2d d = at - t.projector[0];
      const double b1 = (d.x() * e2.y() - d.y() * e2.x()) / area;
      const double b2 = (e1.x() * d.y() - e1.y() * d.x()) / area;
      const double b0 = 1.0 - b1 - b2;
      constexpr double kEdge = -1e-6;
      if (b0 < kEdge || b1 < kEdge || b2 < kEdge)
        continue;
      const Eigen::Vector2d seen =
          b0 * t.camera[0] + b1 * t.camera[1] + b2 * t.camera[2];
      crossed.values[i] = static_cast<float>(seen.x());
      crossed.values[i + 1] = static_cast<float>(seen.y());
      break;
    }
  }
  return crossed;
}

std::shared_ptr<PhMesh3d>
phScanSurfaceMesh(const PhScanSurface &surface,
                  const PhScanSurfaceOptions &options) {
  using Vertex = PhMesh3d::Vertex;
  if (surface.triangulated == 0)
    return nullptr;
  const int columns = surface.columns;
  const int rows = surface.rows;

  // How far apart two neighbouring nodes are on a face square to the camera at
  // this depth: what their spacing across the picture covers there. From the
  // nodes themselves, so no lens is needed: the median of the joins it has.
  std::vector<double> ratios;
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column + 1 < columns; ++column)
      if (surface.isKnown(column, row) && surface.isKnown(column + 1, row)) {
        const PhVector3f &p = surface.at(column, row);
        const PhVector3f &q = surface.at(column + 1, row);
        const double depth = 0.5 * (p.z() + q.z());
        // Across the picture only: a slant in depth is what is being judged.
        const double across = std::hypot(p.x() - q.x(), p.y() - q.y());
        ratios.push_back(across / depth);
      }
  if (ratios.empty())
    return nullptr;
  std::nth_element(ratios.begin(), ratios.begin() + ratios.size() / 2,
                   ratios.end());
  const double stepPerDepth = ratios[ratios.size() / 2];

  const auto joined = [&](const PhVector3f &p, const PhVector3f &q) {
    const double depth = 0.5 * (p.z() + q.z());
    return (p - q).norm() <= options.edgeLimit * stepPerDepth * depth *
                                 // A diagonal is longer by its nature.
                                 1.5;
  };

  std::vector<int> index(static_cast<size_t>(columns) * rows, -1);
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  const auto vertexOf = [&](int column, int row) {
    const size_t i = static_cast<size_t>(row) * columns + column;
    if (index[i] < 0) {
      index[i] = static_cast<int>(vertices.size());
      const PhVector3f &p = surface.points[i];
      Vertex vertex;
      vertex.position = PhVector3f(p.x(), -p.y(), p.z());
      vertex.normal = PhVector3f::Zero();
      vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
      vertex.texCoord =
          PhVector2f((static_cast<float>(column * surface.spacing) + 0.5f) /
                         static_cast<float>(surface.cameraWidth),
                     (static_cast<float>(row * surface.spacing) + 0.5f) /
                         static_cast<float>(surface.cameraHeight));
      vertices.push_back(vertex);
    }
    return static_cast<uint32_t>(index[i]);
  };
  // Seen from the camera, each of these goes round clockwise: the face's front
  // is the side the camera saw.
  const auto triangle = [&](int c0, int r0, int c1, int r1, int c2, int r2) {
    if (!surface.isKnown(c0, r0) || !surface.isKnown(c1, r1) ||
        !surface.isKnown(c2, r2))
      return;
    const PhVector3f &a = surface.at(c0, r0);
    const PhVector3f &b = surface.at(c1, r1);
    const PhVector3f &c = surface.at(c2, r2);
    if (!joined(a, b) || !joined(b, c) || !joined(c, a))
      return;
    indices.insert(indices.end(),
                   {vertexOf(c0, r0), vertexOf(c1, r1), vertexOf(c2, r2)});
  };
  for (int row = 0; row + 1 < rows; ++row)
    for (int column = 0; column + 1 < columns; ++column) {
      triangle(column, row, column + 1, row, column, row + 1);
      triangle(column + 1, row, column + 1, row + 1, column, row + 1);
    }
  if (indices.empty())
    return nullptr;

  // Each place's normal: its faces', weighted by their area.
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    Vertex &a = vertices[indices[i]];
    Vertex &b = vertices[indices[i + 1]];
    Vertex &c = vertices[indices[i + 2]];
    const PhVector3f face(
        (b.position - a.position).cross(c.position - a.position));
    a.normal = a.normal + face;
    b.normal = b.normal + face;
    c.normal = c.normal + face;
  }
  for (Vertex &vertex : vertices) {
    const float length = vertex.normal.norm();
    vertex.normal = length > 0.0f ? PhVector3f(vertex.normal / length)
                                  : PhVector3f(0.0f, 0.0f, -1.0f);
  }

  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  PhMesh3d::PhSubMesh3d sub;
  sub.indexCount = static_cast<uint32_t>(indices.size());
  mesh->addSubMesh(sub);
  return mesh;
}
