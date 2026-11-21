#include "cv/PhSlamMap.hpp"

#include "device/depthcamera/PhDepthCamera.hpp"

#include <algorithm>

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
  for (const auto &[id, keyframe] : _keyframes) {
    _grid.insert(keyframe.points, keyframe.pose);
    if (_options.surface)
      _tsdf.integrate(keyframe.points, keyframe.pose);
  }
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
