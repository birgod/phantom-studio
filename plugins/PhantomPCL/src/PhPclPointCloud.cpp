#include "PhPclPointCloud.hpp"

#include <core/PhColor.hpp>

#include <algorithm>
#include <cmath>

#include <pcl/octree/octree_pointcloud_pointvector.h>

namespace PhPcl {

namespace {

uint8_t toByte(float v) {
  return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

} // namespace

pcl::PointCloud<pcl::PointXYZRGB>::Ptr toPcl(const PhPointCloud &cloud) {
  auto out = std::make_shared<pcl::PointCloud<pcl::PointXYZRGB>>();
  const uint32_t count = cloud.getPointCount();
  out->reserve(count);
  PhVector3f position;
  PhColor color;
  for (uint32_t i = 0; i < count; ++i) {
    if (!cloud.readPosition(i, position))
      continue;
    if (!cloud.readColor(i, color))
      color = PhColor::White;
    pcl::PointXYZRGB point(toByte(color.r), toByte(color.g), toByte(color.b));
    point.x = position.x();
    point.y = position.y();
    point.z = position.z();
    out->push_back(point);
  }
  out->width = static_cast<uint32_t>(out->size());
  out->height = 1;
  out->is_dense = true;

  out->header.frame_id = cloud.getFrameId();
  out->header.stamp = cloud.getTimestampNs() / 1000;
  const Eigen::Matrix4f pose = cloud.getSensorToLocal().toEigen();
  out->sensor_origin_ = pose.col(3);
  out->sensor_orientation_ =
      Eigen::Quaternionf(Eigen::Matrix3f(pose.topLeftCorner<3, 3>()));
  return out;
}

PhPointCloud fromPcl(const pcl::PointCloud<pcl::PointXYZRGB> &cloud) {
  std::vector<PhPointCloud::Point> points;
  points.reserve(cloud.size());
  for (const auto &point : cloud) {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
        !std::isfinite(point.z))
      continue;
    PhPointCloud::Point out;
    out.position = PhVector3f(point.x, point.y, point.z);
    out.color =
        PhColor(point.r / 255.0f, point.g / 255.0f, point.b / 255.0f, 1.0f);
    points.push_back(out);
  }
  PhPointCloud out;
  out.setPoints(points);
  out.setFrameId(cloud.header.frame_id);
  out.setTimestampNs(cloud.header.stamp * 1000);

  PhMatrix4f pose = PhMatrix4f::Identity();
  pose.toEigen().topLeftCorner<3, 3>() =
      cloud.sensor_orientation_.toRotationMatrix();
  pose.toEigen().col(3) = cloud.sensor_origin_;
  pose.toEigen()(3, 3) = 1.0f;
  out.setSensorToLocal(pose);
  return out;
}

PhPointCloud voxelDownsample(const PhPointCloud &cloud, float leafSize) {
  if (!(leafSize > 0.0f) || cloud.getPointCount() == 0)
    return cloud;
  const auto input = toPcl(cloud);
  // The octree only buckets the points. Its own voxel-centroid container sums
  // whole points, packed RGB included, and divides that float -- the colour
  // comes out as noise -- so each voxel is averaged here instead.
  pcl::octree::OctreePointCloudPointVector<pcl::PointXYZRGB> octree(leafSize);
  octree.setInputCloud(input);
  octree.addPointsFromInputCloud();

  pcl::PointCloud<pcl::PointXYZRGB> centroids;
  for (auto it = octree.leaf_depth_begin(); it != octree.leaf_depth_end();
       ++it) {
    const auto &indices = it.getLeafContainer().getPointIndicesVector();
    if (indices.empty())
      continue;
    Eigen::Vector3f position = Eigen::Vector3f::Zero();
    Eigen::Vector3f color = Eigen::Vector3f::Zero();
    for (const auto index : indices) {
      const pcl::PointXYZRGB &point = (*input)[index];
      position += point.getVector3fMap();
      color += Eigen::Vector3f(point.r, point.g, point.b);
    }
    const float n = static_cast<float>(indices.size());
    position /= n;
    color /= n;
    pcl::PointXYZRGB centroid(static_cast<uint8_t>(std::lround(color.x())),
                              static_cast<uint8_t>(std::lround(color.y())),
                              static_cast<uint8_t>(std::lround(color.z())));
    centroid.getVector3fMap() = position;
    centroids.push_back(centroid);
  }
  centroids.width = static_cast<uint32_t>(centroids.size());
  centroids.height = 1;
  centroids.header = input->header;
  centroids.sensor_origin_ = input->sensor_origin_;
  centroids.sensor_orientation_ = input->sensor_orientation_;
  return fromPcl(centroids);
}

} // namespace PhPcl
