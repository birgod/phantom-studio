#pragma once

#include <core/PhPointCloud.hpp>

#include <pcl/point_cloud.h>
#include <pcl/point_types.h>

// Adapter between the engine's PhPointCloud and PCL's typed clouds -- what a
// sensor's point cloud goes through to reach any PCL algorithm, and comes back
// through to reach the renderer.
//
// The header travels too: frame id, timestamp (PCL counts microseconds) and
// the sensor pose (PhPointCloud::getSensorToLocal <-> sensor_origin_ /
// sensor_orientation_), so a cloud keeps saying where it was measured from.
// Intensity has no slot in PointXYZRGB and is dropped.
namespace PhPcl {

pcl::PointCloud<pcl::PointXYZRGB>::Ptr toPcl(const PhPointCloud &cloud);
PhPointCloud fromPcl(const pcl::PointCloud<pcl::PointXYZRGB> &cloud);

// One point per occupied cube of side `leafSize` metres, at the centroid of
// the points in it, with their mean colour. What a depth camera's 400k points
// need before anything per-point runs on them.
PhPointCloud voxelDownsample(const PhPointCloud &cloud, float leafSize);

} // namespace PhPcl
