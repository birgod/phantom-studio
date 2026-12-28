#include "core/PhMeshRays.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace {

// More make it smaller and the ray slower.
constexpr uint32_t kRun = 32; // triangles

constexpr float kInfinity = std::numeric_limits<float>::infinity();

} // namespace

// Möller–Trumbore, for the nearest of all that are tried.
struct PhMeshRayTest {
  const PhMesh3d::Vertex *vertices;
  const uint32_t *indices;
  uint32_t vertexCount;
  PhVector3f origin;
  PhVector3f direction;

  PhMeshRayHit best;
  float farthest;
  uint32_t bestRun = ~0u;

  PhMeshRayTest(const PhMesh3d &mesh, const PhVector3f &origin,
                const PhVector3f &direction, float farthest)
      : vertices(mesh.vertices().data()),
        indices(reinterpret_cast<const uint32_t *>(mesh.indexData().data())),
        vertexCount(mesh.vertexCount()), origin(origin), direction(direction),
        farthest(farthest) {}

  void take(uint32_t number, const PhMeshRays::Run &run) {
    for (uint32_t i = 0; i + 2 < run.indexCount; i += 3) {
      const uint32_t *at = indices + run.firstIndex + i;
      take(number, run.vertexOffset + at[0], run.vertexOffset + at[1],
           run.vertexOffset + at[2], run.materialSlot);
    }
  }

  void take(uint32_t run, uint32_t i0, uint32_t i1, uint32_t i2,
            uint32_t slot) {
    if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
      return;
    const PhVector3f v0 = vertices[i0].position;
    const PhVector3f e1 = vertices[i1].position - v0;
    const PhVector3f e2 = vertices[i2].position - v0;
    const PhVector3f p = direction.cross(e2);
    const float det = e1.dot(p);
    // Edge-on, by how the ray lies to the triangle and not by how small the
    // triangle is: a scan's are a millimetre across and less.
    if (det * det <= 1e-12f * e1.squaredNorm() * p.squaredNorm())
      return;
    const float inv = 1.0f / det;
    const PhVector3f tv = origin - v0;
    const float u = tv.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
      return;
    const PhVector3f q = tv.cross(e1);
    const float v = direction.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f)
      return;
    const float t = e2.dot(q) * inv;
    constexpr float eps = 1e-7f;
    if (!(t > eps) || t > farthest ||
        (t == farthest && best.t >= 0.0f && run >= bestRun))
      return;
    farthest = t;
    bestRun = run;
    best.t = t;
    best.materialSlot = slot;
    best.normal = e1.cross(e2);
    best.uv = PhVector2f((1.0f - u - v) * vertices[i0].texCoord +
                         u * vertices[i1].texCoord + v * vertices[i2].texCoord);
  }
};

// Sub-mesh index ranges are relative to each sub-mesh's vertexOffset (the GPU
// adds it at draw time), so mirror that here. No sub-meshes => flat range,
// drawn with the first slot.
std::vector<PhMeshRays::Run> PhMeshRays::runsOf(const PhMesh3d &mesh,
                                                uint32_t most) {
  std::vector<Run> runs;
  if (!mesh.vertexData().data() || !mesh.indexData().data())
    return runs;
  const uint32_t all = mesh.indexCount();
  const auto add = [&](uint32_t first, uint32_t count, uint32_t offset,
                       uint32_t slot) {
    count = first < all ? std::min(count, all - first) / 3 * 3 : 0;
    for (uint32_t at = 0; at < count;) {
      const uint32_t taken = std::min(count - at, most * 3);
      runs.push_back({first + at, taken, offset, slot});
      at += taken;
    }
  };
  if (mesh.subMeshes().empty())
    add(0, all, 0, 0);
  else
    for (const PhMesh3d::PhSubMesh3d &part : mesh.subMeshes())
      add(part.firstIndex, part.indexCount,
          static_cast<uint32_t>(part.vertexOffset), part.materialSlotIndex);
  return runs;
}

PhMeshRays::PhMeshRays(const PhMesh3d &mesh) : _runs(runsOf(mesh, kRun)) {
  const auto vertices = mesh.vertices();
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  std::vector<Box> boxes(_runs.size());
  for (size_t i = 0; i < _runs.size(); ++i) {
    const Run &run = _runs[i];
    Box box{{kInfinity, kInfinity, kInfinity},
            {-kInfinity, -kInfinity, -kInfinity}};
    for (uint32_t k = 0; k < run.indexCount; ++k) {
      const uint32_t at = run.vertexOffset + indices[run.firstIndex + k];
      if (at >= vertices.size())
        continue;
      for (int axis = 0; axis < 3; ++axis) {
        // Not a number is less than nothing: it changes neither.
        box.min[axis] = std::min(box.min[axis], vertices[at].position[axis]);
        box.max[axis] = std::max(box.max[axis], vertices[at].position[axis]);
      }
    }
    boxes[i] = box;
  }
  std::vector<uint32_t> order(_runs.size());
  std::iota(order.begin(), order.end(), 0u);
  if (order.empty())
    return;
  _nodes.reserve(order.size() * 2 - 1);
  build(order, boxes, 0, order.size());
}

void PhMeshRays::build(std::vector<uint32_t> &order,
                       const std::vector<Box> &boxes, size_t first,
                       size_t count) {
  const size_t at = _nodes.size();
  _nodes.emplace_back();
  if (count == 1) {
    _nodes[at] = {boxes[order[first]], order[first], true};
    return;
  }
  const auto middle = [&](uint32_t run, int axis) {
    return boxes[run].min[axis] + boxes[run].max[axis];
  };
  Box all = boxes[order[first]];
  float low[3], high[3];
  for (int axis = 0; axis < 3; ++axis)
    low[axis] = high[axis] = middle(order[first], axis);
  for (size_t i = first + 1; i < first + count; ++i)
    for (int axis = 0; axis < 3; ++axis) {
      const Box &box = boxes[order[i]];
      all.min[axis] = std::min(all.min[axis], box.min[axis]);
      all.max[axis] = std::max(all.max[axis], box.max[axis]);
      const float here = middle(order[i], axis);
      low[axis] = std::min(low[axis], here);
      high[axis] = std::max(high[axis], here);
    }
  int longest = 0;
  for (int axis = 1; axis < 3; ++axis)
    if (high[axis] - low[axis] > high[longest] - low[longest])
      longest = axis;
  const size_t half = count / 2;
  std::nth_element(order.begin() + first, order.begin() + first + half,
                   order.begin() + first + count, [&](uint32_t a, uint32_t b) {
                     const float x = middle(a, longest);
                     const float y = middle(b, longest);
                     // Whatever is not a number: an order all the same.
                     return x < y || (!(y < x) && a < b);
                   });
  build(order, boxes, first, half);
  const auto second = static_cast<uint32_t>(_nodes.size());
  build(order, boxes, first + half, count - half);
  _nodes[at] = {all, second, false};
}

PhMeshRayHit PhMeshRays::nearest(const PhMesh3d &mesh, const PhVector3f &origin,
                                 const PhVector3f &direction,
                                 float farthest) const {
  PhMeshRayTest test(mesh, origin, direction, farthest);
  if (_nodes.empty())
    return test.best;

  // Where it enters a box, or infinity. A little more than the box: a triangle
  // on its side is rounded otherwise.
  const auto enters =
      [&, reach = 4e-6f * origin.cwiseAbs().maxCoeff()](const Box &box) {
        float in = 0.0f;
        float out = test.farthest;
        for (int axis = 0; axis < 3; ++axis) {
          const float slack = reach + 4e-6f * std::max(std::abs(box.min[axis]),
                                                       std::abs(box.max[axis]));
          const float low = box.min[axis] - origin[axis] - slack;
          const float high = box.max[axis] - origin[axis] + slack;
          if (direction[axis] == 0.0f) {
            if (!(low <= 0.0f && high >= 0.0f))
              return kInfinity;
            continue;
          }
          const float inv = 1.0f / direction[axis];
          const float a = low * inv;
          const float b = high * inv;
          in = std::max(in, std::min(a, b));
          out = std::min(out, std::max(a, b));
        }
        return in <= out ? in : kInfinity;
      };

  struct Waiting {
    uint32_t node;
    float at;
  };
  // Halved each time: no deeper than there are bits in a count.
  Waiting waiting[34];
  int count = 0;
  if (const float at = enters(_nodes[0].box); at < kInfinity)
    waiting[count++] = {0, at};
  while (count > 0) {
    const Waiting next = waiting[--count];
    if (next.at > test.farthest)
      continue;
    const Node &node = _nodes[next.node];
    if (node.isRun) {
      test.take(node.next, _runs[node.next]);
      continue;
    }
    Waiting first{next.node + 1, enters(_nodes[next.node + 1].box)};
    Waiting second{node.next, enters(_nodes[node.next].box)};
    if (second.at < first.at)
      std::swap(first, second);
    if (second.at < kInfinity)
      waiting[count++] = second;
    if (first.at < kInfinity)
      waiting[count++] = first;
  }
  return test.best;
}

PhMeshRayHit PhMeshRays::nearestOfAll(const PhMesh3d &mesh,
                                      const PhVector3f &origin,
                                      const PhVector3f &direction,
                                      float farthest) {
  PhMeshRayTest test(mesh, origin, direction, farthest);
  uint32_t number = 0;
  for (const Run &run : runsOf(mesh, ~0u / 3))
    test.take(number++, run);
  return test.best;
}
