#include "core/PhVoxelGrid.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// 21 bits an axis: a million voxels each way of the origin, 10 km at 1 cm.
constexpr int64_t kOffset = int64_t{1} << 20;
constexpr uint64_t kMask = (uint64_t{1} << 21) - 1;

bool inRange(const PhVector3i &index) {
  for (int axis = 0; axis < 3; ++axis)
    if (index[axis] < -kOffset || index[axis] >= kOffset)
      return false;
  return true;
}

// z in the high bits, so keys in order are voxels in z, y, x order.
uint64_t keyOf(const PhVector3i &index) {
  return (static_cast<uint64_t>(index.z() + kOffset) << 42) |
         (static_cast<uint64_t>(index.y() + kOffset) << 21) |
         static_cast<uint64_t>(index.x() + kOffset);
}

PhVector3i indexOfKey(uint64_t key) {
  return PhVector3i(static_cast<int>(int64_t(key & kMask) - kOffset),
                    static_cast<int>(int64_t((key >> 21) & kMask) - kOffset),
                    static_cast<int>(int64_t(key >> 42) - kOffset));
}

} // namespace

PhVoxelGrid::PhVoxelGrid(float voxelSize) : _size(std::max(voxelSize, 1e-4f)) {}

void PhVoxelGrid::setVoxelSize(float metres) {
  _size = std::max(metres, 1e-4f);
  clear();
}

void PhVoxelGrid::clear() { _voxels.clear(); }

PhVector3i PhVoxelGrid::indexOf(const PhVector3f &point) const {
  return PhVector3i(static_cast<int>(std::floor(point.x() / _size)),
                    static_cast<int>(std::floor(point.y() / _size)),
                    static_cast<int>(std::floor(point.z() / _size)));
}

PhVector3f PhVoxelGrid::centreOf(const PhVector3i &index) const {
  return PhVector3f((index.x() + 0.5f) * _size, (index.y() + 0.5f) * _size,
                    (index.z() + 0.5f) * _size);
}

uint32_t PhVoxelGrid::countAt(const PhVector3i &index) const {
  if (!inRange(index))
    return 0;
  const auto found = _voxels.find(keyOf(index));
  return found == _voxels.end() ? 0 : found->second.count;
}

void PhVoxelGrid::insert(const PhVector3f &point, const PhColor &color) {
  if (!std::isfinite(point.x()) || !std::isfinite(point.y()) ||
      !std::isfinite(point.z()))
    return;
  const PhVector3i index = indexOf(point);
  if (!inRange(index))
    return;
  Sum &sum = _voxels[keyOf(index)];
  ++sum.count;
  sum.x += point.x();
  sum.y += point.y();
  sum.z += point.z();
  sum.r += PhColor::floatToByte(color.r);
  sum.g += PhColor::floatToByte(color.g);
  sum.b += PhColor::floatToByte(color.b);
  sum.a += PhColor::floatToByte(color.a);
}

void PhVoxelGrid::vote(const PhVector3f &point, int label) {
  if (label < -1 || !std::isfinite(point.x()) || !std::isfinite(point.y()) ||
      !std::isfinite(point.z()))
    return;
  const PhVector3i index = indexOf(point);
  if (!inRange(index))
    return;
  const auto found = _voxels.find(keyOf(index));
  if (found == _voxels.end())
    return;
  Sum &sum = found->second;
  if (sum.votes == 0) {
    sum.label = static_cast<int16_t>(label);
    sum.votes = 1;
  } else if (sum.label == label) {
    sum.votes = static_cast<uint16_t>(std::min(sum.votes + 1, 65535));
  } else {
    --sum.votes;
  }
}

void PhVoxelGrid::vote(const PhPointCloud &cloud,
                       const std::vector<int16_t> &labels,
                       const PhMatrix4f &cloudToGrid) {
  const Eigen::Matrix4f m = cloudToGrid.toEigen();
  const uint32_t n = std::min<uint32_t>(cloud.getPointCount(),
                                        static_cast<uint32_t>(labels.size()));
  for (uint32_t i = 0; i < n; ++i) {
    PhVector3f p;
    if (!cloud.readPosition(i, p))
      continue;
    const Eigen::Vector4f at = m * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
    vote(PhVector3f(at.x(), at.y(), at.z()), labels[i]);
  }
}

int PhVoxelGrid::labelAt(const PhVector3i &index) const {
  if (!inRange(index))
    return -1;
  const auto found = _voxels.find(keyOf(index));
  return found == _voxels.end() || !found->second.votes ? -1
                                                        : found->second.label;
}

void PhVoxelGrid::insert(const PhPointCloud &cloud,
                         const PhMatrix4f &cloudToGrid) {
  const uint32_t count = cloud.getPointCount();
  const bool moved = !cloudToGrid.isIdentity();
  const auto place = [&](const PhVector3f &p) {
    if (!moved)
      return p;
    const PhMatrix4f &m = cloudToGrid;
    return PhVector3f(
        m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 2) * p.z() + m(0, 3),
        m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 2) * p.z() + m(1, 3),
        m(2, 0) * p.x() + m(2, 1) * p.y() + m(2, 2) * p.z() + m(2, 3));
  };
  _voxels.reserve(_voxels.size() + count / 4);
  if (cloud.isPacked()) {
    const auto *points = reinterpret_cast<const PhPointCloud::PackedPoint *>(
        cloud.getPointData().data());
    for (uint32_t i = 0; i < count; ++i) {
      const auto &p = points[i];
      const PhVector3f at = place(p.position);
      insert(at, PhColor(p.color[0], p.color[1], p.color[2], p.color[3]));
    }
    return;
  }
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f p;
    PhColor color = PhColor::White;
    if (!cloud.readPosition(i, p))
      continue;
    cloud.readColor(i, color);
    insert(place(p), color);
  }
}

std::vector<PhVoxelGrid::Voxel> PhVoxelGrid::voxels(uint32_t minPoints) const {
  std::vector<uint64_t> keys;
  keys.reserve(_voxels.size());
  for (const auto &[key, sum] : _voxels)
    if (sum.count >= minPoints)
      keys.push_back(key);
  std::ranges::sort(keys);
  std::vector<Voxel> out;
  out.reserve(keys.size());
  for (const uint64_t key : keys) {
    const Sum &sum = _voxels.at(key);
    const double n = sum.count;
    Voxel voxel;
    voxel.index = indexOfKey(key);
    voxel.count = sum.count;
    voxel.centroid =
        PhVector3f(static_cast<float>(sum.x / n), static_cast<float>(sum.y / n),
                   static_cast<float>(sum.z / n));
    voxel.color = PhColor(static_cast<uint8_t>(std::lround(sum.r / n)),
                          static_cast<uint8_t>(std::lround(sum.g / n)),
                          static_cast<uint8_t>(std::lround(sum.b / n)),
                          static_cast<uint8_t>(std::lround(sum.a / n)));
    voxel.label = sum.votes ? sum.label : -1;
    out.push_back(voxel);
  }
  return out;
}

PhPointCloud PhVoxelGrid::toPointCloud(PhVoxelPoint point,
                                       uint32_t minPoints) const {
  const std::vector<Voxel> list = voxels(minPoints);
  PhByteArray data(list.size() * sizeof(PhPointCloud::PackedPoint));
  auto *out = reinterpret_cast<PhPointCloud::PackedPoint *>(data.data());
  for (size_t i = 0; i < list.size(); ++i) {
    const Voxel &voxel = list[i];
    PhPointCloud::PackedPoint packed;
    packed.position =
        point == PhVoxelPoint::Centre ? centreOf(voxel.index) : voxel.centroid;
    packed.color[0] = PhColor::floatToByte(voxel.color.r);
    packed.color[1] = PhColor::floatToByte(voxel.color.g);
    packed.color[2] = PhColor::floatToByte(voxel.color.b);
    packed.color[3] = PhColor::floatToByte(voxel.color.a);
    packed.intensity = static_cast<float>(voxel.count);
    std::memcpy(static_cast<void *>(&out[i]), &packed, sizeof(packed));
  }
  PhPointCloud cloud;
  cloud.setPackedPoints(std::move(data), static_cast<uint32_t>(list.size()));
  return cloud;
}

PhAABB PhVoxelGrid::bounds() const {
  PhAABB box;
  for (const auto &[key, sum] : _voxels) {
    const PhVector3f half(_size * 0.5f, _size * 0.5f, _size * 0.5f);
    const PhVector3f centre = centreOf(indexOfKey(key));
    box.expand(PhVector3f(centre - half));
    box.expand(PhVector3f(centre + half));
  }
  return box;
}

PhPointCloud phVoxelDownsample(const PhPointCloud &cloud, float voxelSize,
                               PhVoxelPoint point, uint32_t minPoints) {
  PhVoxelGrid grid(voxelSize);
  grid.insert(cloud);
  PhPointCloud out = grid.toPointCloud(point, minPoints);
  out.setTimestampNs(cloud.getTimestampNs());
  out.setFrameId(cloud.getFrameId());
  out.setSensorToLocal(cloud.getSensorToLocal());
  return out;
}
