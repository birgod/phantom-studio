#include "cv/PhRoomPlanes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <unordered_map>

namespace {

struct Point {
  Eigen::Vector3f at;
  PhColor color;
};

// Two directions along a plane, square to its normal and each other.
void axesOf(const Eigen::Vector3f &normal, Eigen::Vector3f &u,
            Eigen::Vector3f &v) {
  const Eigen::Vector3f other = std::abs(normal.y()) < 0.9f
                                    ? Eigen::Vector3f::UnitY()
                                    : Eigen::Vector3f::UnitX();
  u = other.cross(normal).normalized();
  v = normal.cross(u);
}

uint64_t cellKey(int64_t i, int64_t j) {
  return static_cast<uint64_t>(i + (1 << 30)) << 32 |
         static_cast<uint64_t>(j + (1 << 30));
}

// The largest group of `on` (indices into `points`) whose cells of `gap`
// along the plane touch.
std::vector<size_t> largestPiece(const std::vector<Point> &points,
                                 const std::vector<size_t> &on,
                                 const Eigen::Vector3f &u,
                                 const Eigen::Vector3f &v, float gap) {
  std::unordered_map<uint64_t, std::vector<size_t>> cells;
  for (const size_t index : on) {
    const Eigen::Vector3f &p = points[index].at;
    cells[cellKey(static_cast<int64_t>(std::floor(p.dot(u) / gap)),
                  static_cast<int64_t>(std::floor(p.dot(v) / gap)))]
        .push_back(index);
  }
  std::unordered_map<uint64_t, int> piece;
  std::vector<size_t> sizes;
  for (const auto &[start, members] : cells) {
    if (piece.contains(start))
      continue;
    const int id = static_cast<int>(sizes.size());
    sizes.push_back(0);
    std::vector<uint64_t> front{start};
    piece[start] = id;
    while (!front.empty()) {
      const uint64_t key = front.back();
      front.pop_back();
      sizes[id] += cells[key].size();
      const int64_t i = static_cast<int64_t>(key >> 32) - (1 << 30);
      const int64_t j = static_cast<int64_t>(key & 0xffffffffu) - (1 << 30);
      for (int64_t di = -1; di <= 1; ++di)
        for (int64_t dj = -1; dj <= 1; ++dj) {
          const uint64_t next = cellKey(i + di, j + dj);
          if (cells.contains(next) && !piece.contains(next)) {
            piece[next] = id;
            front.push_back(next);
          }
        }
    }
  }
  const int biggest =
      static_cast<int>(std::ranges::max_element(sizes) - sizes.begin());
  std::vector<size_t> out;
  for (const auto &[key, members] : cells)
    if (piece[key] == biggest)
      out.insert(out.end(), members.begin(), members.end());
  return out;
}

// Andrew's monotone chain, counter-clockwise in (u, v).
std::vector<Eigen::Vector2f> hull(std::vector<Eigen::Vector2f> flat) {
  if (flat.size() < 3)
    return flat;
  std::ranges::sort(flat, [](const auto &a, const auto &b) {
    return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y());
  });
  const auto turn = [](const Eigen::Vector2f &o, const Eigen::Vector2f &a,
                       const Eigen::Vector2f &b) {
    return (a - o).x() * (b - o).y() - (a - o).y() * (b - o).x();
  };
  std::vector<Eigen::Vector2f> out(2 * flat.size());
  size_t k = 0;
  for (size_t i = 0; i < flat.size(); ++i) {
    while (k >= 2 && turn(out[k - 2], out[k - 1], flat[i]) <= 0)
      --k;
    out[k++] = flat[i];
  }
  for (size_t i = flat.size() - 1, t = k + 1; i > 0; --i) {
    while (k >= t && turn(out[k - 2], out[k - 1], flat[i - 1]) <= 0)
      --k;
    out[k++] = flat[i - 1];
  }
  out.resize(k > 1 ? k - 1 : k);
  return out;
}

} // namespace

std::vector<PhRoomPlane> phFindRoomPlanes(const PhPointCloud &cloud,
                                          const PhVector3f &inside,
                                          const PhRoomPlaneOptions &options) {
  std::vector<Point> points;
  points.reserve(cloud.getPointCount());
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    Point point;
    PhVector3f at;
    if (!cloud.readPosition(i, at))
      continue;
    point.at = at.toEigen();
    point.color = PhColor::White;
    cloud.readColor(i, point.color);
    points.push_back(point);
  }
  const Eigen::Vector3f in = inside.toEigen();
  const float level = std::cos(options.levelDegrees * 0.0174533f);
  const float upright = std::sin(options.levelDegrees * 0.0174533f);

  std::vector<size_t> left(points.size());
  for (size_t i = 0; i < left.size(); ++i)
    left[i] = i;
  std::vector<PhRoomPlane> planes;
  // A plane found but too broken up to keep is not looked for again.
  int misses = 0;
  while (static_cast<int>(planes.size()) < options.maxPlanes &&
         left.size() >= options.minPoints && misses < 4) {
    std::vector<PhVector3f> pool;
    pool.reserve(left.size());
    for (const size_t index : left)
      pool.emplace_back(points[index].at);
    const PhPlaneFit fit = phFitPlane(pool, options.tolerance);
    if (!fit.found || fit.inliers < options.minPoints)
      break;
    Eigen::Vector3f normal = fit.plane.normal.toEigen();
    float distance = fit.plane.distance;
    std::vector<size_t> on, off;
    for (const size_t index : left)
      (std::abs(normal.dot(points[index].at) - distance) <= options.tolerance
           ? on
           : off)
          .push_back(index);
    Eigen::Vector3f u, v;
    axesOf(normal, u, v);
    std::vector<size_t> piece = largestPiece(points, on, u, v, options.gap);
    // What is not in the piece goes back to be found in another plane.
    std::ranges::sort(piece);
    for (const size_t index : on)
      if (!std::ranges::binary_search(piece, index))
        off.push_back(index);
    left = std::move(off);
    if (piece.size() < options.minPoints) {
      ++misses;
      continue;
    }

    // Facing the inside.
    if (normal.dot(in) - distance < 0.0f) {
      normal = -normal;
      distance = -distance;
      axesOf(normal, u, v);
    }
    PhRoomPlane plane;
    plane.plane.normal = PhVector3f(normal);
    plane.plane.distance = distance;
    plane.points = piece.size();
    if (std::abs(normal.y()) >= level)
      plane.kind = normal.y() > 0.0f ? PhRoomPlane::Kind::Floor
                                     : PhRoomPlane::Kind::Ceiling;
    else if (std::abs(normal.y()) <= upright)
      plane.kind = PhRoomPlane::Kind::Wall;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    std::vector<Eigen::Vector2f> flat;
    flat.reserve(piece.size());
    for (const size_t index : piece) {
      const Point &p = points[index];
      flat.emplace_back(p.at.dot(u), p.at.dot(v));
      r += p.color.r;
      g += p.color.g;
      b += p.color.b;
    }
    const float n = static_cast<float>(piece.size());
    plane.color = PhColor(r / n, g / n, b / n, 1.0f);
    // u x v is the normal, so counter-clockwise in (u, v) is wound with
    // (b - a) x (c - a) along it.
    for (const Eigen::Vector2f &corner : hull(std::move(flat)))
      plane.outline.emplace_back(
          Eigen::Vector3f(u * corner.x() + v * corner.y() + normal * distance));
    planes.push_back(std::move(plane));
    misses = 0;
  }
  std::ranges::sort(
      planes, [](const auto &a, const auto &b) { return a.points > b.points; });
  // The floor is the biggest level face up and any other at its height (the
  // same floor through a door); another level face up is a table or a step.
  // The ceiling likewise, face down.
  std::optional<float> floor, ceiling;
  for (PhRoomPlane &plane : planes) {
    if (plane.kind != PhRoomPlane::Kind::Floor &&
        plane.kind != PhRoomPlane::Kind::Ceiling)
      continue;
    std::optional<float> &height =
        plane.kind == PhRoomPlane::Kind::Floor ? floor : ceiling;
    if (!height)
      height = plane.plane.distance;
    else if (std::abs(plane.plane.distance - *height) > 2 * options.tolerance)
      plane.kind = PhRoomPlane::Kind::Other;
  }
  return planes;
}

PhMesh3d phRoomPlanesMesh(const std::vector<PhRoomPlane> &planes) {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  for (const PhRoomPlane &plane : planes) {
    if (plane.outline.size() < 3)
      continue;
    const auto first = static_cast<uint32_t>(vertices.size());
    for (const PhVector3f &corner : plane.outline) {
      PhMesh3d::Vertex vertex{};
      vertex.position = corner;
      vertex.normal = plane.plane.normal;
      vertex.color = plane.color;
      vertex.texCoord = PhVector2f(0.0f, 0.0f);
      vertices.push_back(vertex);
    }
    // A fan: the outline is convex.
    for (uint32_t i = 1; i + 1 < plane.outline.size(); ++i)
      for (const uint32_t index : {first, first + i, first + i + 1})
        indices.push_back(index);
  }
  PhMesh3d mesh;
  if (indices.empty())
    return mesh;
  PhByteArray vertexData(vertices.size() * sizeof(PhMesh3d::Vertex));
  std::memcpy(vertexData.data(), vertices.data(), vertexData.size());
  PhByteArray indexData(indices.size() * sizeof(uint32_t));
  std::memcpy(indexData.data(), indices.data(), indexData.size());
  mesh.setVertexData(std::move(vertexData),
                     static_cast<uint32_t>(vertices.size()));
  mesh.setIndexData(std::move(indexData),
                    static_cast<uint32_t>(indices.size()));
  mesh.addSubMesh({0, static_cast<uint32_t>(indices.size()), 0, 0});
  return mesh;
}
