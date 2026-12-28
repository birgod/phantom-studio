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

std::unique_ptr<const PhMeshCutter> PhMeshCutter::of(const PhMesh3d &mesh) {
  if (mesh.topology() != PhMesh3d::Topology::Triangles ||
      mesh.indexCount() < kFew * 3 || mesh.vertexData().empty() ||
      mesh.indexData().size() < size_t(mesh.indexCount()) * sizeof(uint32_t))
    return nullptr;
  const auto vertices = mesh.vertices();
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  auto made = std::make_unique<PhMeshCutter>();
  const auto add = [&](uint32_t subMesh, uint32_t first, uint32_t count,
                       uint32_t offset) {
    const uint32_t end =
        first +
        std::min(count, mesh.indexCount() - std::min(first, mesh.indexCount()));
    for (uint32_t at = first; at < end; at += kPart * 3) {
      Part &part = made->_parts.emplace_back();
      part.subMesh = subMesh;
      part.firstIndex = at;
      part.indexCount = std::min(end - at, kPart * 3);
      for (uint32_t i = at; i < at + part.indexCount; ++i)
        if (const uint32_t vertex = offset + indices[i];
            vertex < vertices.size())
          part.box.expand(vertices[vertex].position);
      made->_indexCount += part.indexCount;
    }
  };
  const auto &subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    add(0, 0, mesh.indexCount(), 0);
  for (size_t i = 0; i < subMeshes.size(); ++i)
    add(static_cast<uint32_t>(i), subMeshes[i].firstIndex,
        subMeshes[i].indexCount,
        static_cast<uint32_t>(subMeshes[i].vertexOffset));

  double across = 0.0;
  for (size_t i = 0; i < made->_parts.size(); ++i) {
    if (i % kBlock == 0)
      made->_blocks.emplace_back();
    Block &block = made->_blocks.back();
    const PhAABB &box = made->_parts[i].box;
    take(block.box, box);
    take(made->_box, box);
    block.end = static_cast<uint32_t>(i + 1);
    if (box.isValid())
      across += (box.max - box.min).norm();
  }
  if (!made->_box.isValid() ||
      across >
          0.5 * made->_parts.size() * (made->_box.max - made->_box.min).norm())
    return nullptr;
  return made;
}

PhMeshCut PhMeshCutter::seen(const PhMatrix4f &transform,
                             const PhViewOccluders *occluders) const {
  PhMeshCut cut;
  const PhViewSides sides(transform);
  if (occluders && occluders->isEmpty())
    occluders = nullptr;
  if (!occluders && sides.showsAll(_box))
    return cut;
  const auto mayShow = [&](const PhAABB &box) {
    return sides.mayShow(box) &&
           !(occluders && occluders->isBehind(box, transform));
  };
  cut._isWhole = false;
  uint32_t drawn = 0;
  uint32_t first = 0;
  for (const Block &block : _blocks) {
    if (mayShow(block.box)) {
      const bool all = !occluders && sides.showsAll(block.box);
      for (uint32_t i = first; i < block.end; ++i) {
        const Part &part = _parts[i];
        if (!all && !mayShow(part.box))
          continue;
        if (!cut._runs.empty()) {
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
        cut._runs.push_back({part.subMesh, part.firstIndex, part.indexCount});
        drawn += part.indexCount;
      }
    }
    first = block.end;
  }
  // Nearly all of it is drawn sooner together with others.
  if (drawn > _indexCount / 10 * 9)
    cut = {};
  return cut;
}