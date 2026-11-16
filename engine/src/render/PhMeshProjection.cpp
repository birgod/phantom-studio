#include "render/PhMeshProjection.hpp"

#include "core/PhMesh3d.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr float kMiss = std::numeric_limits<float>::infinity();

const PhVector3f kBackground(0.13f, 0.14f, 0.16f);
const PhVector3f kClay(0.78f, 0.78f, 0.76f);
const PhVector3f kOutline(0.02f, 0.02f, 0.03f);
const PhVector3f kGrid(0.25f, 0.75f, 0.95f);

PhVector3f vertexPosition(const PhMesh3d &mesh, uint32_t index) {
  PhMesh3d::Vertex vertex;
  std::memcpy(&vertex,
              mesh.getVertexData().data() + index * sizeof(PhMesh3d::Vertex),
              sizeof(PhMesh3d::Vertex));
  return vertex.position;
}

uint32_t indexAt(const PhMesh3d &mesh, uint32_t i) {
  uint32_t index = 0;
  std::memcpy(&index, mesh.getIndexData().data() + i * sizeof(uint32_t),
              sizeof(uint32_t));
  return index;
}

// Every triangle as vertex indices, whether the mesh is split into sub-meshes,
// indexed as one, or not indexed at all.
template <typename Fn> void forEachTriangle(const PhMesh3d &mesh, Fn &&fn) {
  const uint32_t vertexCount = mesh.getVertexCount();
  auto emit = [&](int64_t a, int64_t b, int64_t c) {
    if (a >= 0 && b >= 0 && c >= 0 && a < vertexCount && b < vertexCount &&
        c < vertexCount)
      fn(static_cast<uint32_t>(a), static_cast<uint32_t>(b),
         static_cast<uint32_t>(c));
  };
  if (mesh.getIndexCount() == 0) {
    for (uint32_t i = 0; i + 2 < vertexCount; i += 3)
      emit(i, i + 1, i + 2);
    return;
  }
  auto range = [&](uint32_t first, uint32_t count, int64_t offset) {
    const uint32_t end = std::min(first + count, mesh.getIndexCount());
    for (uint32_t i = first; i + 2 < end; i += 3)
      emit(indexAt(mesh, i) + offset, indexAt(mesh, i + 1) + offset,
           indexAt(mesh, i + 2) + offset);
  };
  if (mesh.getSubMeshes().empty()) {
    range(0, mesh.getIndexCount(), 0);
    return;
  }
  for (const auto &sub : mesh.getSubMeshes())
    range(sub.firstIndex, sub.indexCount, sub.vertexOffset);
}

bool contains(const PhAABB &box, const PhVector3f &p, float slack) {
  for (int i = 0; i < 3; ++i)
    if (p[i] < box.min[i] - slack || p[i] > box.max[i] + slack)
      return false;
  return true;
}

uint8_t toByte(float value) {
  return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace

bool PhMeshProjection::render(const PhMesh3d &mesh, const View &view) {
  _width = _height = 0;
  _depth.clear();
  _normals.clear();
  if (mesh.getTopology() != PhMesh3d::Topology::Triangles ||
      mesh.getVertexCount() < 3)
    return false;

  const PhVector3f forward = view.direction.normalized();
  PhVector3f right = forward.cross(view.up);
  if (!std::isfinite(right.norm()) || right.norm() < 1e-6f)
    right = forward.cross(
        PhVector3f(0.0f, 0.0f, forward.y() < 0.0f ? -1.0f : 1.0f));
  if (!std::isfinite(right.norm()) || right.norm() < 1e-6f)
    return false;
  right.normalize();
  const PhVector3f up = right.cross(forward);

  _region = view.region.isValid() ? view.region : mesh.getLocalBounds();
  if (!_region.isValid())
    return false;

  // The region's extent on the image axes and along the view.
  float aMin = kMiss, aMax = -kMiss, bMin = kMiss, bMax = -kMiss;
  float cMin = kMiss;
  for (int i = 0; i < 8; ++i) {
    const PhVector3f corner(i & 1 ? _region.max.x() : _region.min.x(),
                            i & 2 ? _region.max.y() : _region.min.y(),
                            i & 4 ? _region.max.z() : _region.min.z());
    const float a = corner.dot(right), b = corner.dot(up);
    aMin = std::min(aMin, a);
    aMax = std::max(aMax, a);
    bMin = std::min(bMin, b);
    bMax = std::max(bMax, b);
    cMin = std::min(cMin, corner.dot(forward));
  }
  const int size = std::clamp(view.size, 16, 4096);
  const float extent = std::max(aMax - aMin, bMax - bMin);
  if (!(extent > 0.0f))
    return false;

  // Square pixels, so a ratio read off the picture is a ratio in the mesh.
  _pixelSize = extent / static_cast<float>(size);
  _width = std::clamp(static_cast<int>(std::ceil((aMax - aMin) / _pixelSize)),
                      1, size);
  _height = std::clamp(static_cast<int>(std::ceil((bMax - bMin) / _pixelSize)),
                       1, size);
  _forward = forward;
  _right = right * _pixelSize;
  _down = -up * _pixelSize;
  _origin = right * aMin + up * bMax + forward * cMin;

  _depth.assign(static_cast<size_t>(_width) * _height, kMiss);
  _normals.assign(_depth.size(), PhVector3f::Zero());
  const float slack = _pixelSize * 0.5f;

  forEachTriangle(mesh, [&](uint32_t i0, uint32_t i1, uint32_t i2) {
    const PhVector3f p[3] = {vertexPosition(mesh, i0), vertexPosition(mesh, i1),
                             vertexPosition(mesh, i2)};
    float x[3], y[3], z[3];
    for (int k = 0; k < 3; ++k) {
      x[k] = (p[k].dot(right) - aMin) / _pixelSize;
      y[k] = (bMax - p[k].dot(up)) / _pixelSize;
      z[k] = p[k].dot(forward) - cMin;
    }
    const float area =
        (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if (std::abs(area) < 1e-12f)
      return;

    PhVector3f normal = (p[1] - p[0]).cross(p[2] - p[0]);
    const float length = normal.norm();
    if (!(length > 0.0f))
      return;
    normal /= length;
    if (normal.dot(forward) > 0.0f)
      normal = -normal; // double-sided: the side the view sees

    const int x0 =
        std::max(0, static_cast<int>(std::floor(std::min({x[0], x[1], x[2]}))));
    const int x1 = std::min(
        _width - 1, static_cast<int>(std::ceil(std::max({x[0], x[1], x[2]}))));
    const int y0 =
        std::max(0, static_cast<int>(std::floor(std::min({y[0], y[1], y[2]}))));
    const int y1 = std::min(
        _height - 1, static_cast<int>(std::ceil(std::max({y[0], y[1], y[2]}))));
    const float sign = area > 0.0f ? 1.0f : -1.0f;

    for (int py = y0; py <= y1; ++py) {
      const float sy = py + 0.5f;
      for (int px = x0; px <= x1; ++px) {
        const float sx = px + 0.5f;
        const float w0 =
            sign * ((x[2] - x[1]) * (sy - y[1]) - (y[2] - y[1]) * (sx - x[1]));
        const float w1 =
            sign * ((x[0] - x[2]) * (sy - y[2]) - (y[0] - y[2]) * (sx - x[2]));
        const float w2 =
            sign * ((x[1] - x[0]) * (sy - y[0]) - (y[1] - y[0]) * (sx - x[0]));
        if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
          continue;
        const float depth =
            (w0 * z[0] + w1 * z[1] + w2 * z[2]) / std::abs(area);
        const size_t index = static_cast<size_t>(py) * _width + px;
        if (depth >= _depth[index])
          continue;
        const PhVector3f local =
            _origin + _right * sx + _down * sy + _forward * depth;
        if (!contains(_region, local, slack))
          continue; // cut away: the region is also a section box
        _depth[index] = depth;
        _normals[index] = normal;
      }
    }
  });

  float nearest = kMiss, farthest = 0.0f;
  for (float d : _depth)
    if (d != kMiss) {
      nearest = std::min(nearest, d);
      farthest = std::max(farthest, d);
    }
  if (nearest == kMiss) {
    _width = _height = 0;
    return false;
  }

  _image = PhImage(_width, _height, PhPixelFormat::RGBA8);
  const PhVector3f light = (-forward + up * 0.7f - right * 0.5f).normalized();
  // A step in depth worth outlining: a few pixels' worth of distance, so the
  // rim of a recess reads while a gently sloped surface does not.
  const float edgeStep = _pixelSize * 3.0f;
  const auto depthAt = [&](int px, int py) {
    if (px < 0 || py < 0 || px >= _width || py >= _height)
      return kMiss;
    return _depth[static_cast<size_t>(py) * _width + px];
  };

  uint8_t *out = _image.data();
  for (int py = 0; py < _height; ++py) {
    for (int px = 0; px < _width; ++px) {
      const size_t index = static_cast<size_t>(py) * _width + px;
      const float depth = _depth[index];
      PhVector3f color = kBackground;
      if (depth != kMiss) {
        const PhVector3f &n = _normals[index];
        switch (view.shading) {
        case Shading::Shaded:
          color = kClay * (0.22f + 0.78f * std::max(0.0f, n.dot(light)));
          break;
        case Shading::Depth: {
          const float t = farthest > nearest
                              ? (depth - nearest) / (farthest - nearest)
                              : 0.0f;
          const float shade = 1.0f - 0.8f * t;
          color = PhVector3f(shade, shade, shade);
          break;
        }
        case Shading::Normal:
          color = n * 0.5f + PhVector3f(0.5f, 0.5f, 0.5f);
          break;
        }
        if (view.shading != Shading::Normal) {
          for (auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const float neighbour = depthAt(px + dx, py + dy);
            if (neighbour == kMiss || std::abs(neighbour - depth) > edgeStep) {
              color = kOutline;
              break;
            }
          }
        }
      }
      if (view.grid) {
        // Tenths of the width and height; the middle ones stronger.
        const auto onLine = [](int p, int extent, int tenth) {
          return static_cast<int>(static_cast<int64_t>(extent) * tenth / 10) ==
                 p;
        };
        for (int tenth = 1; tenth < 10; ++tenth) {
          if (onLine(px, _width, tenth) || onLine(py, _height, tenth)) {
            const float strength = tenth == 5 ? 0.75f : 0.35f;
            color = color * (1.0f - strength) + kGrid * strength;
            break;
          }
        }
      }
      out[index * 4] = toByte(color.x());
      out[index * 4 + 1] = toByte(color.y());
      out[index * 4 + 2] = toByte(color.z());
      out[index * 4 + 3] = 255;
    }
  }
  return true;
}

PhMeshProjection::Hit PhMeshProjection::probe(float x, float y) const {
  Hit hit;
  hit.pixel = PhVector2f(x, y);
  const int px = static_cast<int>(std::floor(x));
  const int py = static_cast<int>(std::floor(y));
  if (px < 0 || py < 0 || px >= _width || py >= _height)
    return hit;
  const size_t index = static_cast<size_t>(py) * _width + px;
  if (_depth[index] == kMiss)
    return hit;
  hit.hit = true;
  hit.position = _origin + _right * x + _down * y + _forward * _depth[index];
  hit.normal = _normals[index];
  return hit;
}

PhMeshProjection::Result
PhMeshProjection::result(const std::vector<PhVector2f> &probes) const {
  Result result;
  result.image = std::make_shared<PhImage>(_image.width(), _image.height(),
                                           _image.format());
  std::memcpy(result.image->data(), _image.data(), _image.totalBytes());
  result.pixelSize = _pixelSize;
  result.origin = _origin;
  result.right = _right;
  result.down = _down;
  result.forward = _forward;
  result.region = _region;
  result.probes.reserve(probes.size());
  for (const PhVector2f &pixel : probes)
    result.probes.push_back(probe(pixel.x(), pixel.y()));
  return result;
}

PH_REGISTRATION {
  PhEnum<PhMeshProjection::Shading>("MeshProjectionShading")
      .module("Render")
      .value("Shaded", PhMeshProjection::Shading::Shaded)
      .value("Depth", PhMeshProjection::Shading::Depth)
      .value("Normal", PhMeshProjection::Shading::Normal);

  PhType<PhMeshProjection::View>("MeshProjectionView")
      .module("Render")
      .constructor<>()
      .property("direction", &PhMeshProjection::View::direction)
      .property("up", &PhMeshProjection::View::up)
      .property("region", &PhMeshProjection::View::region)
      .property("size", &PhMeshProjection::View::size)
      .property("shading", &PhMeshProjection::View::shading)
      .property("grid", &PhMeshProjection::View::grid);

  PhType<PhMeshProjection::Hit>("MeshProjectionHit")
      .module("Render")
      .constructor<>()
      .property("pixel", &PhMeshProjection::Hit::pixel)
      .property("hit", &PhMeshProjection::Hit::hit)
      .property("position", &PhMeshProjection::Hit::position)
      .property("normal", &PhMeshProjection::Hit::normal);

  PhType<PhMeshProjection::Result>("MeshProjection")
      .module("Render")
      .constructor<>()
      .property("image", &PhMeshProjection::Result::image)
      .property("pixelSize", &PhMeshProjection::Result::pixelSize)
      .property("origin", &PhMeshProjection::Result::origin)
      .property("right", &PhMeshProjection::Result::right)
      .property("down", &PhMeshProjection::Result::down)
      .property("forward", &PhMeshProjection::Result::forward)
      .property("region", &PhMeshProjection::Result::region)
      .property("probes", &PhMeshProjection::Result::probes);
}
