#include "cv/PhSlamMap.hpp"

#include "cv/PhClassNames.hpp"
#include "cv/PhSegmentation.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/sensor/PhTrackedObjects.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace {

// A point's label that says nothing (PhVoxelGrid::vote).
constexpr int16_t kNoVote = -2;

} // namespace

PhSlamMap::PhSlamMap(const PhSlamMapOptions &options) : _options(options) {
  _grid.setVoxelSize(_options.resolution);
  _tsdf.setVoxelSize(_options.resolution);
}

void PhSlamMap::setOptions(const PhSlamMapOptions &options) {
  const bool regrid = options.resolution != _options.resolution ||
                      options.minPoints != _options.minPoints ||
                      options.surface != _options.surface;
  _options = options;
  if (regrid) {
    _grid.setVoxelSize(_options.resolution);
    _tsdf.setVoxelSize(_options.resolution);
    rebuild();
  }
}

PhPointCloud PhSlamMap::pointsOf(const PhSlamFrame &frame) const {
  if (!frame.depth)
    return {};
  PhDepthOps::PointCloudParams params;
  params.stride = std::max(1, _options.stride);
  params.maxDepth = _options.maxDepth;
  params.axes = PhSensorAxes::Scene;
  const PhPointCloud points = PhDepthOps::depthToPointCloud(
      *frame.depth, frame.intrinsics, frame.color.get(), params);
  return phVoxelDownsample(points, _options.resolution);
}

void PhSlamMap::addKeyframe(int64_t id, const PhSlamFrame &frame,
                            const PhMatrix4f &pose) {
  Keyframe &keyframe = _keyframes[id];
  keyframe.points = pointsOf(frame);
  keyframe.pose = pose;
  keyframe.timeNs = frame.timeNs;
  _grid.insert(keyframe.points, pose);
  if (_options.surface)
    _tsdf.integrate(keyframe.points, pose);
  ++_version;
}

void PhSlamMap::updatePoses(const std::vector<PhSlamKeyframe> &keyframes) {
  bool moved = false;
  for (const PhSlamKeyframe &given : keyframes) {
    const auto found = _keyframes.find(given.id);
    if (found == _keyframes.end() || found->second.pose == given.pose)
      continue;
    found->second.pose = given.pose;
    moved = true;
  }
  if (moved)
    rebuild();
}

void PhSlamMap::clear() {
  _keyframes.clear();
  _grid.clear();
  _tsdf.clear();
  ++_version;
}

void PhSlamMap::rebuild() {
  _grid.clear();
  _tsdf.clear();
  for (const auto &[id, keyframe] : _keyframes)
    _grid.insert(keyframe.points, keyframe.pose);
  // Votes go to voxels already there: every keyframe's points first.
  for (const auto &[id, keyframe] : _keyframes)
    if (!keyframe.labels.empty())
      _grid.vote(keyframe.points, keyframe.labels, keyframe.pose);
  if (_options.surface)
    for (const auto &[id, keyframe] : _keyframes)
      _tsdf.integrate(keyframe.points, keyframe.pose);
  ++_version;
}

PhPointCloud PhSlamMap::points(PhVoxelPoint point) const {
  return _grid.toPointCloud(point, _options.minPoints);
}

std::vector<PhVector3f> PhSlamMap::path() const {
  std::vector<PhVector3f> out;
  out.reserve(_keyframes.size());
  for (const auto &[id, keyframe] : _keyframes)
    out.emplace_back(keyframe.pose(0, 3), keyframe.pose(1, 3),
                     keyframe.pose(2, 3));
  return out;
}

PhMesh3d PhSlamMap::surface() const {
  // A voxel only one keyframe measured is as doubtful here as in points().
  return _options.surface ? _tsdf.mesh(std::max(_options.minPoints, 1u))
                          : PhMesh3d();
}

void PhSlamMap::labelKeyframe(int64_t id, const PhSegmentation &segmentation,
                              const PhCameraIntrinsics &intrinsics) {
  const auto found = _keyframes.find(id);
  if (found == _keyframes.end() || !found->second.labels.empty() ||
      !intrinsics.isValid() || segmentation.width <= 0)
    return;
  Keyframe &keyframe = found->second;
  const uint32_t count = keyframe.points.getPointCount();
  keyframe.labels.assign(count, -1);
  // The segmentation may be of another size than the lens was measured on.
  const float sx = static_cast<float>(segmentation.width) / intrinsics.width;
  const float sy = static_cast<float>(segmentation.height) / intrinsics.height;
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f p;
    if (!keyframe.points.readPosition(i, p) || p.z() <= 0.0f)
      continue;
    // Scene axes back to optical: y down.
    const PhVector2f pixel =
        intrinsics.project(PhVector3f(p.x(), -p.y(), p.z()));
    const int u = static_cast<int>(std::lround(pixel.x() * sx));
    const int v = static_cast<int>(std::lround(pixel.y() * sy));
    const int segment = segmentation.segmentAt(u, v);
    // On a segment's edge it may be what is behind: no vote either way.
    if (segmentation.segmentAt(u - 1, v) != segment ||
        segmentation.segmentAt(u + 1, v) != segment ||
        segmentation.segmentAt(u, v - 1) != segment ||
        segmentation.segmentAt(u, v + 1) != segment)
      keyframe.labels[i] = kNoVote;
    else if (segment >= 0)
      keyframe.labels[i] =
          static_cast<int16_t>(segmentation.segments[segment].label);
  }
  _grid.vote(keyframe.points, keyframe.labels, keyframe.pose);
  ++_version;
}

bool PhSlamMap::isLabelled(int64_t id) const {
  const auto found = _keyframes.find(id);
  return found != _keyframes.end() && !found->second.labels.empty();
}

PhPointCloud
PhSlamMap::classPoints(const std::vector<std::string> &names) const {
  const auto voxels = _grid.voxels(_options.minPoints);
  PhByteArray data(voxels.size() * sizeof(PhPointCloud::PackedPoint));
  auto *out = reinterpret_cast<PhPointCloud::PackedPoint *>(data.data());
  for (size_t i = 0; i < voxels.size(); ++i) {
    PhPointCloud::PackedPoint packed;
    packed.position = voxels[i].centroid;
    if (voxels[i].label >= 0) {
      const PhColor colour =
          phObjectLabelColour(phClassName(names, voxels[i].label));
      packed.color[0] = PhColor::floatToByte(colour.r);
      packed.color[1] = PhColor::floatToByte(colour.g);
      packed.color[2] = PhColor::floatToByte(colour.b);
    } else {
      packed.color[0] = packed.color[1] = packed.color[2] = 90;
    }
    packed.intensity = static_cast<float>(voxels[i].label);
    std::memcpy(static_cast<void *>(&out[i]), &packed, sizeof(packed));
  }
  PhPointCloud cloud;
  cloud.setPackedPoints(std::move(data), static_cast<uint32_t>(voxels.size()));
  return cloud;
}

std::vector<PhObject3d> PhSlamMap::things(uint32_t minVoxels,
                                          float smallest) const {
  std::map<int, std::vector<PhVector3f>> byClass;
  for (const auto &voxel : _grid.voxels(_options.minPoints))
    if (voxel.label >= 0)
      byClass[voxel.label].push_back(voxel.centroid);
  std::vector<PhObject3d> out;
  for (const auto &[label, centroids] : byClass)
    // A voxel's centroid lies in it, so cells of the voxels' size touch
    // where the voxels do.
    for (const auto &group :
         phClusterPoints(centroids, _options.resolution, minVoxels)) {
      PhObject3d thing;
      thing.label = label;
      thing.score = 1.0f;
      for (const uint32_t i : group)
        thing.points.push_back(centroids[i]);
      phUprightBox(thing);
      // The voxels' centroids are inside the voxels: the box reaches their
      // faces.
      const float side = _options.resolution;
      thing.size = PhVector3f(thing.size.x() + side, thing.size.y() + side,
                              thing.size.z() + side);
      if (std::max({thing.size.x(), thing.size.y(), thing.size.z()}) >=
          smallest)
        out.push_back(std::move(thing));
    }
  std::ranges::stable_sort(out, std::greater{},
                           [](const PhObject3d &t) { return t.points.size(); });
  return out;
}
