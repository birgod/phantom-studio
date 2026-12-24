#include "core/PhMeshBoolean.hpp"

#include "core/PhMeshParts.hpp"
#include "core/PhMeshRebuild.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <manifold/manifold.h>

using namespace PhMeshParts;
using Eigen::Vector3f;
using manifold::Manifold;

namespace {

// Position, normal, colour, texture coordinates. The normal right after the
// position is what the library turns along with the surface.
constexpr size_t kNumbers = 12;
constexpr uint8_t kHasNormals = 2; // MeshGL::HasNormals

struct Made {
  Manifold solid;
  std::unordered_map<uint32_t, uint32_t> slotOf; // by the id of its triangles
  bool facesIn = false;
};

// Whether every edge is gone along as often one way as the other. ⚠️ The library
// reads past its own arrays when it is not so, before it looks.
bool isClosed(const std::vector<uint32_t> &corners,
              const std::vector<uint32_t> &pointOf) {
  std::array<std::vector<uint64_t>, 2> ways;
  for (size_t i = 0; i + 2 < corners.size(); i += 3)
    for (size_t k = 0; k < 3; ++k) {
      const uint64_t a = pointOf[corners[i + k]],
                     b = pointOf[corners[i + (k + 1) % 3]];
      ways[a < b ? 0 : 1].push_back(std::min(a, b) << 32 | std::max(a, b));
    }
  for (auto &way : ways)
    std::ranges::sort(way);
  return ways[0] == ways[1];
}

// Nothing when it is not closed, or holds nothing.
std::optional<Made> madeOf(const PhMesh3d &mesh) {
  const Soup soup = soupOf(mesh);
  const Points points = pointsOf(soup.vertices);
  const auto at = [&](uint32_t vertex) -> const Vector3f & {
    return points.at[points.of[vertex]];
  };

  Vector3f middle = Vector3f::Zero();
  for (const Vector3f &point : points.at) {
    if (!point.allFinite())
      return std::nullopt;
    middle += point / static_cast<float>(points.at.size());
  }
  double volume = 0.0, area = 0.0;
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const Eigen::Vector3d a = (at(soup.indices[i]) - middle).cast<double>(),
                          b = (at(soup.indices[i + 1]) - middle).cast<double>(),
                          c = (at(soup.indices[i + 2]) - middle).cast<double>();
    volume += a.dot(b.cross(c)) / 6.0;
    area += (b - a).cross(c - a).norm() / 2.0;
  }
  // A sheet, however its two sides are joined.
  if (!(std::abs(volume) > 1e-6 * std::pow(area, 1.5)))
    return std::nullopt;

  Made made;
  const bool turned = volume < 0.0;
  const float agreement = windingOf(soup);
  // Outwards, all of it: the triangles, and the normals on them.
  const float side = turned ? -agreement : agreement;
  made.facesIn = turned && agreement > 0.0f;

  manifold::MeshGL in;
  in.numProp = kNumbers;
  in.vertProperties.reserve(soup.vertices.size() * kNumbers);
  for (uint32_t v = 0; v < soup.vertices.size(); ++v) {
    const Vertex &vertex = soup.vertices[v];
    const Vector3f place = at(v), normal = vertex.normal.toEigen() * side;
    in.vertProperties.insert(in.vertProperties.end(),
                             {place.x(), place.y(), place.z(), normal.x(),
                              normal.y(), normal.z(), vertex.color.r,
                              vertex.color.g, vertex.color.b, vertex.color.a,
                              vertex.texCoord.x(), vertex.texCoord.y()});
  }
  // The first vertex of each place is the one the others are.
  std::vector<uint32_t> firstAt(points.at.size(), kNone);
  for (uint32_t v = 0; v < soup.vertices.size(); ++v) {
    uint32_t &first = firstAt[points.of[v]];
    if (first == kNone) {
      first = v;
      continue;
    }
    in.mergeFromVert.push_back(v);
    in.mergeToVert.push_back(first);
  }

  uint32_t id = Manifold::ReserveIDs(static_cast<uint32_t>(soup.ranges.size()));
  for (const auto &range : soup.ranges) {
    const size_t before = in.triVerts.size();
    for (uint32_t i = range.firstIndex;
         i + 2 < range.firstIndex + range.indexCount; i += 3) {
      const uint32_t a = soup.indices[i];
      uint32_t b = soup.indices[i + 1], c = soup.indices[i + 2];
      // One with two corners in one place, as at the pole of a ball, is an
      // edge, there twice.
      if (points.of[a] == points.of[b] || points.of[b] == points.of[c] ||
          points.of[c] == points.of[a])
        continue;
      if (turned)
        std::swap(b, c);
      in.triVerts.insert(in.triVerts.end(), {a, b, c});
    }
    if (in.triVerts.size() == before)
      continue;
    in.runIndex.push_back(static_cast<uint32_t>(before));
    in.runOriginalID.push_back(id);
    in.runFlags.push_back(kHasNormals);
    made.slotOf[id++] = range.materialSlotIndex;
  }
  in.runIndex.push_back(static_cast<uint32_t>(in.triVerts.size()));
  if (!isClosed(in.triVerts, points.of))
    return std::nullopt;

  made.solid = Manifold(in);
  if (made.solid.Status() != Manifold::Error::NoError || made.solid.IsEmpty())
    return std::nullopt;
  return made;
}

} // namespace

namespace PhMeshBoolean {

struct Solid::Impl {
  std::optional<Made> made;
  int holes = 0;
};

Solid::Solid(const Mesh &mesh) : _impl(std::make_unique<Impl>()) {
  if (!mesh || !mesh->isValid() ||
      mesh->topology() != PhMesh3d::Topology::Triangles)
    return;
  _impl->made = madeOf(*mesh);
  if (_impl->made)
    return;
  PhMeshRebuild::Holes holes;
  const Mesh closed = PhMeshRebuild::closeHoles(mesh, 0, &holes);
  if (holes.closed == 0)
    return;
  _impl->made = madeOf(*closed);
  if (_impl->made)
    _impl->holes = holes.closed;
}
Solid::~Solid() = default;
Solid::Solid(Solid &&) noexcept = default;
Solid &Solid::operator=(Solid &&) noexcept = default;

bool Solid::isSolid() const { return _impl->made.has_value(); }
int Solid::holes() const { return _impl->holes; }

Mesh combine(std::span<const Operand> operands, Operation operation) {
  const Mesh nothing = std::make_shared<PhMesh3d>();
  std::vector<Manifold> solids;
  std::unordered_map<uint32_t, uint32_t> slotOf;
  bool facesIn = false;
  for (const Operand &operand : operands) {
    const bool isTakenFrom =
        operation == Operation::Subtract && &operand == &operands.front();
    if (!operand.solid || !operand.solid->isSolid()) {
      if (isTakenFrom)
        return nothing;
      continue;
    }
    const Made &made = *operand.solid->_impl->made;
    if (solids.empty())
      facesIn = made.facesIn;
    const Eigen::Matrix4f place = operand.place.toEigen();
    const Eigen::Matrix3f shape = place.topLeftCorner<3, 3>();
    // How much of a box the size of its sides is left of it.
    const float sides =
        shape.col(0).norm() * shape.col(1).norm() * shape.col(2).norm();
    if (!place.allFinite() ||
        !(std::abs(shape.determinant()) > 1e-6f * sides)) {
      if (isTakenFrom || operation == Operation::Intersect)
        return nothing;
      continue;
    }
    manifold::mat3x4 to;
    for (int column = 0; column < 4; ++column)
      for (int row = 0; row < 3; ++row)
        to[column][row] = place(row, column);
    solids.push_back(made.solid.Transform(to));
    for (const auto &[id, slot] : made.slotOf)
      slotOf[id] = slot + operand.slots;
  }
  if (solids.empty())
    return nothing;
  const auto type = operation == Operation::Union ? manifold::OpType::Add
                    : operation == Operation::Subtract
                        ? manifold::OpType::Subtract
                        : manifold::OpType::Intersect;
  const manifold::MeshGL out = Manifold::BatchBoolean(solids, type).GetMeshGL();
  if (out.triVerts.empty() || out.numProp != kNumbers)
    return nothing;

  std::vector<Vertex> vertices(out.NumVert());
  for (size_t v = 0; v < vertices.size(); ++v) {
    const float *from = &out.vertProperties[v * kNumbers];
    Vector3f normal(from[3], from[4], from[5]);
    if (normal.squaredNorm() > 1e-30f)
      normal.normalize();
    if (facesIn)
      normal = -normal;
    vertices[v] = {PhVector3f(from[0], from[1], from[2]), PhVector3f(normal),
                   PhColor(from[6], from[7], from[8], from[9]),
                   PhVector2f(from[10], from[11])};
  }
  // A range for each material, whichever of them it is from.
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> bySlot;
  for (size_t run = 0; run < out.runOriginalID.size(); ++run) {
    const auto known = slotOf.find(out.runOriginalID[run]);
    const uint32_t slot = known == slotOf.end() ? 0 : known->second;
    auto held = std::ranges::find(bySlot, slot,
                                  [](const auto &each) { return each.first; });
    if (held == bySlot.end())
      held = bySlot.insert(held, {slot, {}});
    held->second.insert(
        held->second.end(),
        out.triVerts.begin() + static_cast<ptrdiff_t>(out.runIndex[run]),
        out.triVerts.begin() + static_cast<ptrdiff_t>(out.runIndex[run + 1]));
  }
  std::ranges::sort(bySlot, {}, [](const auto &each) { return each.first; });
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
  for (const auto &[slot, corners] : bySlot) {
    if (corners.empty())
      continue;
    ranges.push_back({static_cast<uint32_t>(indices.size()),
                      static_cast<uint32_t>(corners.size()), 0, slot});
    indices.insert(indices.end(), corners.begin(), corners.end());
  }
  if (facesIn)
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
      std::swap(indices[i + 1], indices[i + 2]);
  return meshOf(vertices, indices, ranges);
}

} // namespace PhMeshBoolean
