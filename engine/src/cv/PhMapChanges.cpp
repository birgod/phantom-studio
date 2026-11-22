#include "cv/PhMapChanges.hpp"

#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "cv/PhRoomPlanes.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace {

// 21 bits a coordinate, offset so negative voxels pack too.
uint64_t keyOf(const Eigen::Vector3f &p, float size) {
  constexpr int64_t kOffset = 1 << 20;
  constexpr uint64_t kMask = (1u << 21) - 1;
  const auto at = [&](float v) {
    return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v / size)) +
                                 kOffset) &
           kMask;
  };
  return at(p.z()) << 42 | at(p.y()) << 21 | at(p.x());
}

Eigen::Vector3f centreOf(const Eigen::Vector3f &p, float size) {
  return Eigen::Vector3f((std::floor(p.x() / size) + 0.5f) * size,
                         (std::floor(p.y() / size) + 0.5f) * size,
                         (std::floor(p.z() / size) + 0.5f) * size);
}

Eigen::Vector3f transform(const Eigen::Matrix4f &m, const Eigen::Vector3f &p) {
  return m.block<3, 3>(0, 0) * p + m.block<3, 1>(0, 3);
}

// The lens of a picture of the depth's size.
PhCameraIntrinsics lensFor(const PhImage &depth,
                           const PhCameraIntrinsics &intrinsics) {
  return intrinsics.width == depth.width() &&
                 intrinsics.height == depth.height()
             ? intrinsics
             : intrinsics.resized(depth.width(), depth.height());
}

} // namespace

PhExpectedDepth phExpectedDepth(const std::vector<PhVector3f> &reference,
                                float voxelSize, const PhMatrix4f &mapToCamera,
                                const PhCameraIntrinsics &intrinsics) {
  PhExpectedDepth out;
  out.width = intrinsics.width;
  out.height = intrinsics.height;
  const size_t area = static_cast<size_t>(out.width) * out.height;
  out.depth.assign(area, 0.0f);
  out.point.assign(area, -1);
  if (!intrinsics.isValid())
    return out;
  const Eigen::Matrix4f m = mapToCamera.toEigen();
  for (size_t i = 0; i < reference.size(); ++i) {
    const Eigen::Vector3f c = transform(m, reference[i].toEigen());
    if (c.z() < 0.05f)
      continue;
    // Scene axes to optical: y down.
    const PhVector2f pixel =
        intrinsics.project(PhVector3f(c.x(), -c.y(), c.z()));
    // The voxel's face, as big as it is there; a near one is capped, as it
    // covers what is behind it anyway.
    const float half =
        std::min(0.5f * voxelSize * intrinsics.fx / c.z(), 40.0f);
    const int x0 = std::max(static_cast<int>(std::lround(pixel.x() - half)), 0);
    const int x1 = std::min(static_cast<int>(std::lround(pixel.x() + half)),
                            out.width - 1);
    const int y0 = std::max(static_cast<int>(std::lround(pixel.y() - half)), 0);
    const int y1 = std::min(static_cast<int>(std::lround(pixel.y() + half)),
                            out.height - 1);
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) {
        const size_t at = static_cast<size_t>(y) * out.width + x;
        if (out.point[at] < 0 || c.z() < out.depth[at]) {
          out.depth[at] = c.z();
          out.point[at] = static_cast<int32_t>(i);
        }
      }
  }
  return out;
}

void PhMapChangeDetector::setReference(std::vector<PhVector3f> points) {
  _reference = std::move(points);
  _through.assign(_reference.size(), 0);
  _added.clear();
  _surfaces.clear();
  if (!_reference.empty()) {
    std::vector<PhPointCloud::Point> cloud;
    cloud.reserve(_reference.size());
    Eigen::Vector3f middle = Eigen::Vector3f::Zero();
    for (const PhVector3f &p : _reference) {
      cloud.push_back({p, PhColor::White, 0.0f});
      middle += p.toEigen();
    }
    middle /= static_cast<float>(_reference.size());
    PhPointCloud reference;
    reference.setPoints(cloud);
    PhRoomPlaneOptions find;
    find.tolerance = 0.8f * options.voxelSize;
    // As many points as half a square metre of the map.
    find.minPoints = static_cast<size_t>(
        std::max(0.5f / (options.voxelSize * options.voxelSize), 20.0f));
    for (const PhRoomPlane &plane :
         phFindRoomPlanes(reference, PhVector3f(middle), find)) {
      if (plane.kind == PhRoomPlane::Kind::Other || plane.outline.size() < 3)
        continue;
      Surface surface;
      surface.normal = plane.plane.normal.toEigen();
      surface.distance = plane.plane.distance;
      for (const PhVector3f &corner : plane.outline)
        surface.outline.push_back(corner.toEigen());
      _surfaces.push_back(std::move(surface));
    }
  }
  ++_version;
}

bool PhMapChangeDetector::onRoomSurface(const Eigen::Vector3f &p,
                                        float margin) const {
  for (const Surface &surface : _surfaces) {
    if (std::abs(surface.normal.dot(p) - surface.distance) > margin)
      continue;
    // Inside the outline (convex, wound about the normal), give or take the
    // margin.
    bool inside = true;
    const size_t n = surface.outline.size();
    for (size_t i = 0; i < n && inside; ++i) {
      const Eigen::Vector3f &a = surface.outline[i];
      const Eigen::Vector3f edge = surface.outline[(i + 1) % n] - a;
      const float length = edge.norm();
      if (length > 1e-6f)
        inside = edge.cross(p - a).dot(surface.normal) / length >= -margin;
    }
    if (inside)
      return true;
  }
  return false;
}

void PhMapChangeDetector::clear() {
  _reference.clear();
  _surfaces.clear();
  _through.clear();
  _added.clear();
  _learning.clear();
  _looks = 0;
  ++_version;
}

void PhMapChangeDetector::learn(const PhImage &depth,
                                const PhCameraIntrinsics &intrinsics,
                                const PhMatrix4f &cameraToMap) {
  if (depth.format() != PhPixelFormat::R32F || !intrinsics.isValid())
    return;
  if (_looks == 0)
    _learning.setVoxelSize(options.voxelSize);
  const PhCameraIntrinsics k = lensFor(depth, intrinsics);
  const Eigen::Matrix4f m = cameraToMap.toEigen();
  const auto *values = reinterpret_cast<const float *>(depth.data());
  const int stride = std::max(options.stride, 1);
  // One point a voxel a look: a voxel's count is the looks that saw it.
  PhVoxelGrid look(options.voxelSize);
  for (int y = 0; y < depth.height(); y += stride)
    for (int x = 0; x < depth.width(); x += stride) {
      const float z = values[static_cast<size_t>(y) * depth.width() + x];
      if (!(z > 0.0f) || (options.farthest > 0.0f && z > options.farthest))
        continue;
      const PhVector3f o =
          k.deproject(static_cast<float>(x), static_cast<float>(y), z);
      look.insert(
          PhVector3f(transform(m, Eigen::Vector3f(o.x(), -o.y(), o.z()))));
    }
  for (const auto &voxel : look.voxels())
    _learning.insert(voxel.centroid);
  ++_looks;
}

void PhMapChangeDetector::finishLearning(uint32_t looks) {
  std::vector<PhVector3f> points;
  for (const auto &voxel : _learning.voxels(std::max(looks, 1u)))
    points.push_back(voxel.centroid);
  _learning.clear();
  _looks = 0;
  setReference(std::move(points));
}

void PhMapChangeDetector::observe(const PhImage &depth,
                                  const PhCameraIntrinsics &intrinsics,
                                  const PhMatrix4f &cameraToMap) {
  if (_reference.empty() || depth.format() != PhPixelFormat::R32F ||
      !intrinsics.isValid())
    return;
  const PhCameraIntrinsics k = lensFor(depth, intrinsics);
  const Eigen::Matrix4f toMap = cameraToMap.toEigen();
  const Eigen::Matrix4f toCamera = toMap.inverse();
  const PhExpectedDepth expected =
      phExpectedDepth(_reference, options.voxelSize, PhMatrix4f(toCamera), k);
  const int w = depth.width(), h = depth.height();
  const auto *measured = reinterpret_cast<const float *>(depth.data());
  const int stride = std::max(options.stride, 1);
  const float size = options.voxelSize;
  const auto marginAt = [&](float z) {
    return options.margin + options.marginPerMetre * z;
  };

  std::vector<char> through(_reference.size(), 0),
      present(_reference.size(), 0);
  std::unordered_set<uint64_t> hits;
  for (int y = 0; y < h; y += stride)
    for (int x = 0; x < w; x += stride) {
      const float z = measured[static_cast<size_t>(y) * w + x];
      if (!(z > 0.0f) || (options.farthest > 0.0f && z > options.farthest))
        continue;
      // The reference around this pixel: a pose a little off moves its
      // edges by a few pixels.
      float low = std::numeric_limits<float>::max(), high = 0.0f;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          const int nx = x + dx * stride, ny = y + dy * stride;
          if (nx < 0 || ny < 0 || nx >= w || ny >= h)
            continue;
          const size_t at = static_cast<size_t>(ny) * w + nx;
          if (expected.point[at] < 0)
            continue;
          low = std::min(low, expected.depth[at]);
          high = std::max(high, expected.depth[at]);
        }
      if (high == 0.0f)
        continue; // never mapped
      const float margin = marginAt(z);
      const size_t here = static_cast<size_t>(y) * w + x;
      const int32_t point = expected.point[here];
      if (z < low - margin) {
        const PhVector3f o =
            k.deproject(static_cast<float>(x), static_cast<float>(y), z);
        const Eigen::Vector3f p =
            transform(toMap, Eigen::Vector3f(o.x(), -o.y(), o.z()));
        if (onRoomSurface(p, margin))
          continue;
        const uint64_t key = keyOf(p, size);
        if (hits.insert(key).second && !_added.contains(key))
          _added[key].centre = PhVector3f(centreOf(p, size));
      } else if (z > high + margin) {
        if (point >= 0)
          through[point] = 1;
      } else if (point >= 0 && std::abs(z - expected.depth[here]) <= margin) {
        present[point] = 1;
      }
    }

  const int16_t cap = static_cast<int16_t>(2 * std::max(options.confirm, 1));
  const auto confirmed = [&](int16_t score) {
    return score >= options.confirm;
  };
  bool changed = false;
  for (size_t i = 0; i < _reference.size(); ++i) {
    const int16_t before = _through[i];
    int16_t after = before;
    if (through[i] && !present[i])
      after = std::min<int16_t>(before + 1, cap);
    else if (present[i] && !through[i])
      after = std::max<int16_t>(before - 1, 0);
    _through[i] = after;
    changed |= confirmed(before) != confirmed(after);
  }
  // Added voxels: seen again counts up; seen through (the camera measures
  // past where it is) counts down; out of sight or hidden, as it was.
  for (auto it = _added.begin(); it != _added.end();) {
    Added &voxel = it->second;
    const int16_t before = voxel.score;
    if (hits.contains(it->first)) {
      voxel.score = std::min<int16_t>(voxel.score + 1, cap);
    } else {
      const Eigen::Vector3f c = transform(toCamera, voxel.centre.toEigen());
      if (c.z() > 0.05f) {
        const PhVector2f pixel = k.project(PhVector3f(c.x(), -c.y(), c.z()));
        const int px = static_cast<int>(std::lround(pixel.x()));
        const int py = static_cast<int>(std::lround(pixel.y()));
        if (px >= 0 && py >= 0 && px < w && py < h) {
          const float z = measured[static_cast<size_t>(py) * w + px];
          if (z > c.z() + marginAt(c.z()))
            voxel.score = static_cast<int16_t>(voxel.score - 1);
        }
      }
    }
    changed |= confirmed(before) != confirmed(voxel.score);
    if (voxel.score <= 0)
      it = _added.erase(it);
    else
      ++it;
  }
  if (changed)
    ++_version;
}

std::vector<PhVector3f> PhMapChangeDetector::added() const {
  std::vector<std::pair<uint64_t, PhVector3f>> keyed;
  for (const auto &[key, voxel] : _added)
    if (voxel.score >= options.confirm)
      keyed.emplace_back(key, voxel.centre);
  // The same order every time.
  std::ranges::sort(keyed, {}, &std::pair<uint64_t, PhVector3f>::first);
  std::vector<PhVector3f> out;
  out.reserve(keyed.size());
  for (const auto &[key, centre] : keyed)
    out.push_back(centre);
  return out;
}

std::vector<PhVector3f> PhMapChangeDetector::removed() const {
  std::vector<PhVector3f> out;
  for (size_t i = 0; i < _reference.size(); ++i)
    if (_through[i] >= options.confirm)
      out.push_back(_reference[i]);
  return out;
}

std::vector<PhObject3d> PhMapChangeDetector::things() const {
  std::vector<PhObject3d> out;
  for (const int label : {kAdded, kRemoved}) {
    const std::vector<PhVector3f> voxels =
        label == kAdded ? added() : removed();
    for (const auto &group :
         phClusterPoints(voxels, options.voxelSize, options.minVoxels)) {
      PhObject3d thing;
      thing.label = label;
      thing.score = 1.0f;
      for (const uint32_t i : group)
        thing.points.push_back(voxels[i]);
      phUprightBox(thing);
      // Voxels' centres: the box reaches their faces.
      const float side = options.voxelSize;
      thing.size = PhVector3f(thing.size.x() + side, thing.size.y() + side,
                              thing.size.z() + side);
      out.push_back(std::move(thing));
    }
  }
  std::ranges::stable_sort(out, std::greater{},
                           [](const PhObject3d &t) { return t.points.size(); });
  return out;
}
