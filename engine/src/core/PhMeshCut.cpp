#include "core/PhMeshCut.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhViewOccluders.hpp"
#include "math/PhViewSides.hpp"

#include <algorithm>

namespace {

// Of triangles: with smaller ones fewer are drawn for nothing, but in more
// draws.
constexpr uint32_t kPart = 256;
constexpr uint32_t kFew = 1500;
constexpr size_t kBlock = 16; // parts
// Of indices: drawing so many is as quick as another draw.
constexpr uint32_t kGap = 4 * kPart * 3;

void take(PhAABB &box, const PhAABB &other) {
  if (!other.isValid())
    return;
  box.expand(other.min);
  box.expand(other.max);
}

} // namespace

void PhMeshCutter::add(const PhMeshRegion &region, const PhMesh3d &mesh,
                       std::span<const PhMesh3d::Vertex> vertices,
                       uint32_t vertexOffset) {
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  const uint32_t first = std::min(region.firstIndex, mesh.indexCount());
  const uint32_t end =
      first + std::min(region.indexCount, mesh.indexCount() - first);
  for (uint32_t at = first, i = 0; at < end; at += kPart * 3, ++i) {
    Part part{{}, region.subMesh, at, std::min(end - at, kPart * 3)};
    for (uint32_t k = at; k < at + part.indexCount; ++k)
      if (const uint32_t vertex = vertexOffset + indices[k];
          vertex < vertices.size())
        part.box.expand(vertices[vertex].position);
    if (i % kBlock == 0)
      _blocks.push_back({{}, 0, region.place});
    take(_blocks.back().box, part.box);
    take(_box, part.box);
    _indexCount += part.indexCount;
    _parts.push_back(part);
    _blocks.back().end = static_cast<uint32_t>(_parts.size());
  }
}

std::unique_ptr<const PhMeshCutter> PhMeshCutter::of(const PhMesh3d &mesh) {
  if (mesh.topology() != PhMesh3d::Topology::Triangles ||
      mesh.indexCount() < kFew * 3 || mesh.vertexData().empty() ||
      mesh.indexData().size() < size_t(mesh.indexCount()) * sizeof(uint32_t))
    return nullptr;
  auto made = std::make_unique<PhMeshCutter>();
  const auto &subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    made->add({0, 0, 0, mesh.indexCount()}, mesh, mesh.vertices(), 0);
  for (uint32_t i = 0; i < subMeshes.size(); ++i)
    made->add({0, i, subMeshes[i].firstIndex, subMeshes[i].indexCount}, mesh,
              mesh.vertices(),
              static_cast<uint32_t>(subMeshes[i].vertexOffset));

  double across = 0.0;
  for (const Part &part : made->_parts)
    if (part.box.isValid())
      across += (part.box.max - part.box.min).norm();
  if (!made->_box.isValid() ||
      across >
          0.5 * made->_parts.size() * (made->_box.max - made->_box.min).norm())
    return nullptr;
  return made;
}

std::unique_ptr<const PhMeshCutter>
PhMeshCutter::ofPlaces(const PhMesh3d &mesh,
                       std::span<const PhMesh3d::Vertex> vertices,
                       std::span<const PhMeshRegion> regions) {
  if (mesh.indexData().size() < size_t(mesh.indexCount()) * sizeof(uint32_t))
    return nullptr;
  auto made = std::make_unique<PhMeshCutter>();
  for (const PhMeshRegion &region : regions)
    made->add(region, mesh, vertices, 0);
  return made;
}

void PhMeshCutter::growPlaces(std::vector<PhAABB> &boxes) const {
  for (const Block &block : _blocks) {
    if (block.place >= boxes.size())
      boxes.resize(block.place + 1);
    take(boxes[block.place], block.box);
  }
}
PhMeshCut PhMeshCutter::seen(const PhMatrix4f &transform,
                             const PhViewOccluders *occluders,
                             std::span<const uint8_t> levels,
                             uint8_t level) const {
  PhMeshCut cut;
  const PhViewSides sides(transform);
  if (occluders && occluders->isEmpty())
    occluders = nullptr;
  if (levels.empty() && !occluders && sides.showsAll(_box))
    return cut;
  const auto mayShow = [&](const PhAABB &box) {
    return sides.mayShow(box) &&
           !(occluders && occluders->isBehind(box, transform));
  };
  cut._isWhole = false;
  uint32_t drawn = 0;
  uint32_t first = 0;
  bool isAlone = false; // what is before it is drawn from another level
  for (const Block &block : _blocks) {
    if (!levels.empty() && levels[block.place] != level) {
      isAlone = true;
    } else if (mayShow(block.box)) {
      const bool all = !occluders && sides.showsAll(block.box);
      for (uint32_t i = first; i < block.end; ++i) {
        const Part &part = _parts[i];
        if (!all && !mayShow(part.box))
          continue;
        if (!cut._runs.empty() && !isAlone) {
          PhMeshCut::Run &last = cut._runs.back();
          const uint32_t end = last.firstIndex + last.indexCount;
          if (last.subMesh == part.subMesh && part.firstIndex >= end &&
              part.firstIndex - end <= kGap) {
            const uint32_t now = part.firstIndex + part.indexCount;
            drawn += now - end;
            last.indexCount = now - last.firstIndex;
            continue;
          }
        }
        isAlone = false;
        cut._runs.push_back({part.subMesh, part.firstIndex, part.indexCount});
        drawn += part.indexCount;
      }
    }
    first = block.end;
  }
  // Nearly all of it is drawn sooner together with others.
  if (levels.empty() && drawn > _indexCount / 10 * 9)
    cut = {};
  return cut;
}