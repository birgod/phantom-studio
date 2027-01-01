#include "core/PhBoneWeights.hpp"

#include "math/PhBoxTree.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <unordered_map>

#include <Eigen/Sparse>
#include <Eigen/SparseCholesky>

namespace {

using Vec3 = Eigen::Vector3d;

// Of the nearest bones, as many are asked whether they are to be seen.
constexpr int kAsked = 6;
constexpr double kLeast = 0.01; // a weight less than this is none

struct Surface {
  std::vector<Vec3> places;      // each once, whatever its normal
  std::vector<uint32_t> placeOf; // of each vertex
  std::vector<std::array<uint32_t, 3>> triangles;
  std::vector<uint32_t> part; // of each place: what hangs together
  uint32_t parts = 0;
};

Surface surfaceOf(const PhMesh3d &mesh) {
  Surface out;
  const auto vertices = mesh.vertices();
  const PhAABB &bounds = mesh.localBounds();
  const double size =
      std::max(1e-9, double((bounds.max - bounds.min).toEigen().norm()));
  struct Key {
    int64_t x, y, z;
    bool operator==(const Key &) const = default;
  };
  struct Hash {
    size_t operator()(const Key &key) const {
      return static_cast<size_t>(key.x * 73856093 ^ key.y * 19349663 ^
                                 key.z * 83492791);
    }
  };
  std::unordered_map<Key, uint32_t, Hash> known;
  known.reserve(vertices.size());
  out.placeOf.reserve(vertices.size());
  for (const PhMesh3d::Vertex &vertex : vertices) {
    const Vec3 at = vertex.position.toEigen().cast<double>();
    const Vec3 grid = at / (size * 1e-6);
    const Key key{std::llround(grid.x()), std::llround(grid.y()),
                  std::llround(grid.z())};
    const auto [found, isNew] =
        known.emplace(key, static_cast<uint32_t>(out.places.size()));
    if (isNew)
      out.places.push_back(at);
    out.placeOf.push_back(found->second);
  }
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  const auto take = [&](uint32_t first, uint32_t count, int32_t offset) {
    for (uint32_t i = first; i + 2 < first + count; i += 3) {
      std::array<uint32_t, 3> corners{};
      bool isIn = true;
      for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t at = mesh.indexCount() ? indices[i + k] + offset : i + k;
        isIn = isIn && at < vertices.size();
        corners[k] = isIn ? out.placeOf[at] : 0;
      }
      if (isIn && corners[0] != corners[1] && corners[1] != corners[2] &&
          corners[2] != corners[0])
        out.triangles.push_back(corners);
    }
  };
  if (mesh.indexCount() == 0)
    take(0, mesh.vertexCount(), 0);
  else if (mesh.subMeshes().empty())
    take(0, mesh.indexCount(), 0);
  else
    for (const auto &part : mesh.subMeshes())
      take(part.firstIndex,
           std::min(part.indexCount, mesh.indexCount() - part.firstIndex),
           part.vertexOffset);

  out.part.resize(out.places.size());
  std::iota(out.part.begin(), out.part.end(), 0u);
  const auto top = [&](uint32_t at) {
    while (out.part[at] != at)
      at = out.part[at] = out.part[out.part[at]];
    return at;
  };
  for (const auto &[a, b, c] : out.triangles) {
    out.part[top(b)] = top(a);
    out.part[top(c)] = top(a);
  }
  std::vector<uint32_t> number(out.places.size(), ~0u);
  for (uint32_t i = 0; i < out.part.size(); ++i) {
    const uint32_t at = top(i);
    if (number[at] == ~0u)
      number[at] = out.parts++;
  }
  for (uint32_t i = 0; i < out.part.size(); ++i)
    out.part[i] = top(i);
  for (uint32_t &part : out.part)
    part = number[part];
  return out;
}

// Whether the line from one to the other goes through the triangle.
bool crosses(const Vec3 &from, const Vec3 &to, const Vec3 &a, const Vec3 &b,
             const Vec3 &c) {
  const Vec3 way = to - from;
  const Vec3 ab = b - a, ac = c - a;
  const Vec3 p = way.cross(ac);
  const double det = ab.dot(p);
  if (std::abs(det) < 1e-18)
    return false;
  const Vec3 s = from - a;
  const double u = s.dot(p) / det;
  if (u < 0.0 || u > 1.0)
    return false;
  const Vec3 q = s.cross(ab);
  const double v = way.dot(q) / det;
  if (v < 0.0 || u + v > 1.0)
    return false;
  const double t = ac.dot(q) / det;
  return t > 1e-4 && t < 1.0 - 1e-4;
}

// Whether a part of the surface is between the place and a bone, but for what
// is next to the place itself.
struct Sight {
  const Surface &surface;
  PhBoxTree tree;

  explicit Sight(const Surface &s) : surface(s) {
    std::vector<PhAABB> boxes(s.triangles.size());
    for (size_t i = 0; i < boxes.size(); ++i)
      for (const uint32_t corner : s.triangles[i])
        boxes[i].expand(
            PhVector3f(Eigen::Vector3f(s.places[corner].cast<float>())));
    tree.build(boxes);
  }
  bool isClear(uint32_t place, const Vec3 &to) const {
    const Vec3 &from = surface.places[place];
    const Vec3 way = to - from;
    if (way.squaredNorm() < 1e-24)
      return true;
    bool clear = true;
    tree.alongRay(PhVector3f(Eigen::Vector3f(from.cast<float>())),
                  PhVector3f(Eigen::Vector3f(way.cast<float>())),
                  [&](uint32_t i) {
                    const auto &[a, b, c] = surface.triangles[i];
                    if (!clear || a == place || b == place || c == place ||
                        surface.part[a] != surface.part[place])
                      return;
                    clear = !crosses(from, to, surface.places[a],
                                     surface.places[b], surface.places[c]);
                  });
    return clear;
  }
};

Vec3 nearestOn(const PhBoneLine &bone, const Vec3 &at) {
  const Vec3 from = bone.from.toEigen().cast<double>();
  const Vec3 along = bone.to.toEigen().cast<double>() - from;
  const double squared = along.squaredNorm();
  return squared > 1e-24
             ? Vec3(from + along * std::clamp((at - from).dot(along) / squared,
                                              0.0, 1.0))
             : from;
}

using Row = std::vector<std::pair<uint32_t, float>>; // bone, weight

PhMesh3d::Influence influenceOf(Row row) {
  std::ranges::sort(row, std::greater(), &Row::value_type::second);
  row.resize(std::min<size_t>(row.size(), 4));
  float whole = 0.0f;
  for (const auto &[bone, weight] : row)
    whole += weight;
  PhMesh3d::Influence out;
  out.weights = PhVector4f(0.0f, 0.0f, 0.0f, 0.0f);
  for (size_t k = 0; k < row.size(); ++k) {
    out.joints[k] = static_cast<uint16_t>(row[k].first);
    out.weights[static_cast<int>(k)] = row[k].second / whole;
  }
  return out;
}

} // namespace

std::vector<PhMesh3d::Influence>
phBoneWeights(const PhMesh3d &mesh, std::span<const PhBoneLine> bones,
              const std::atomic<bool> *stop) {
  const auto isOver = [&] { return stop && stop->load(); };
  if (bones.empty() || bones.size() > 0xffff ||
      mesh.topology() != PhMesh3d::Topology::Triangles || !mesh.isValid())
    return {};
  const Surface surface = surfaceOf(mesh);
  const size_t count = surface.places.size();
  if (surface.triangles.empty())
    return {};

  // ── What bone warms each place, and how much ───────────────────────────
  const Sight sight(surface);
  struct Warmth {
    std::array<uint32_t, 4> bones{};
    int how = 0; // many of them, as near
    double distance = 0.0;
  };
  std::vector<Warmth> warmth(count);
  std::vector<std::pair<double, uint32_t>> nearest(bones.size());
  for (uint32_t i = 0; i < count; ++i) {
    if (i % 1024 == 0 && isOver())
      return {};
    const Vec3 &at = surface.places[i];
    for (uint32_t b = 0; b < bones.size(); ++b)
      nearest[b] = {(nearestOn(bones[b], at) - at).norm(), b};
    const size_t asked = std::min<size_t>(kAsked, nearest.size());
    std::partial_sort(nearest.begin(),
                      nearest.begin() + static_cast<ptrdiff_t>(asked),
                      nearest.end());
    Warmth &warm = warmth[i];
    for (size_t k = 0; k < asked && warm.how < 4; ++k) {
      const auto &[distance, bone] = nearest[k];
      if (warm.how && distance > warm.distance * 1.001)
        break;
      if (!sight.isClear(i, nearestOn(bones[bone], at)))
        continue;
      if (!warm.how)
        warm.distance = distance;
      warm.bones[warm.how++] = bone;
    }
  }

  // ── How the surface leads it on ────────────────────────────────────────
  std::vector<double> area(count, 0.0);
  std::vector<Eigen::Triplet<double>> leads;
  leads.reserve(surface.triangles.size() * 12 + count);
  double whole = 0.0;
  for (const auto &corners : surface.triangles) {
    const Vec3 &a = surface.places[corners[0]];
    const Vec3 &b = surface.places[corners[1]];
    const Vec3 &c = surface.places[corners[2]];
    const double twice = (b - a).cross(c - a).norm();
    if (!(twice > 1e-24))
      continue;
    whole += twice * 0.5;
    for (int k = 0; k < 3; ++k) {
      area[corners[k]] += twice / 6.0;
      // Of the angle at each corner, to the side across from it.
      const uint32_t i = corners[(k + 1) % 3], j = corners[(k + 2) % 3];
      const Vec3 &at = surface.places[corners[k]];
      const double cotangent =
          (surface.places[i] - at).dot(surface.places[j] - at) / twice;
      // Never the other way: a weight is to stay between none and all.
      const double lead = std::max(cotangent, 1e-3) * 0.5;
      leads.emplace_back(i, j, -lead);
      leads.emplace_back(j, i, -lead);
      leads.emplace_back(i, i, lead);
      leads.emplace_back(j, j, lead);
    }
  }
  if (!(whole > 0.0))
    return {};
  const double size = std::sqrt(whole);
  std::vector<char> isWarm(surface.parts);
  std::vector<double> takes(count, 0.0);
  for (size_t i = 0; i < count; ++i) {
    if (warmth[i].how) {
      const double distance = std::max(warmth[i].distance, size * 1e-4);
      takes[i] = area[i] / (distance * distance);
      if (takes[i] > 0.0)
        isWarm[surface.part[i]] = true;
    }
    // None at all where a part sees no bone, and it could not be solved.
    leads.emplace_back(static_cast<int>(i), static_cast<int>(i),
                       takes[i] + 1e-12 * whole / (size * size));
  }
  Eigen::SparseMatrix<double> matrix(static_cast<int>(count),
                                     static_cast<int>(count));
  matrix.setFromTriplets(leads.begin(), leads.end());
  if (isOver())
    return {};
  const Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> solver(matrix);
  const bool isSolved = solver.info() == Eigen::Success;
  std::vector<Row> rows(count);
  if (isSolved) {
    std::vector<std::vector<uint32_t>> warms(bones.size());
    for (uint32_t i = 0; i < count; ++i)
      for (int k = 0; k < warmth[i].how; ++k)
        warms[warmth[i].bones[k]].push_back(i);
    Eigen::VectorXd heat(static_cast<int>(count));
    for (uint32_t b = 0; b < bones.size(); ++b) {
      if (warms[b].empty())
        continue;
      if (isOver())
        return {};
      heat.setZero();
      for (const uint32_t i : warms[b])
        heat[i] = takes[i] / warmth[i].how;
      const Eigen::VectorXd warm = solver.solve(heat);
      for (uint32_t i = 0; i < count; ++i)
        if (isWarm[surface.part[i]] && warm[i] > kLeast)
          rows[i].emplace_back(b, static_cast<float>(warm[i]));
    }
  }

  // ── What is left follows what is next to it ────────────────────────────
  std::vector<PhAABB> known(count);
  bool isAny = false;
  for (size_t i = 0; i < count; ++i)
    if (!rows[i].empty()) {
      known[i].expand(
          PhVector3f(Eigen::Vector3f(surface.places[i].cast<float>())));
      isAny = true;
    }
  PhBoxTree tree;
  if (isAny)
    tree.build(known);
  std::vector<Row> others(count);
  for (uint32_t i = 0; i < count; ++i) {
    if (!rows[i].empty())
      continue;
    const Vec3 &at = surface.places[i];
    uint32_t next = ~0u;
    float best = std::numeric_limits<float>::max();
    if (isAny)
      tree.around(PhVector3f(Eigen::Vector3f(at.cast<float>())), 1e18f,
                  [&](uint32_t id) {
                    const auto far =
                        static_cast<float>((surface.places[id] - at).norm());
                    if (far < best) {
                      best = far;
                      next = id;
                    }
                    return best;
                  });
    if (next != ~0u) {
      others[i] = rows[next];
      continue;
    }
    uint32_t bone = 0;
    double least = std::numeric_limits<double>::max();
    for (uint32_t b = 0; b < bones.size(); ++b)
      if (const double far = (nearestOn(bones[b], at) - at).norm();
          far < least) {
        least = far;
        bone = b;
      }
    others[i] = {{bone, 1.0f}};
  }

  std::vector<PhMesh3d::Influence> out;
  out.reserve(surface.placeOf.size());
  for (const uint32_t place : surface.placeOf)
    out.push_back(
        influenceOf(rows[place].empty() ? others[place] : rows[place]));
  return out;
}
