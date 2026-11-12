#include "PhPclRegistration.hpp"
#include "PhPclPointCloud.hpp"
#include <algorithm>
#include <cmath>
#include <pcl/features/normal_3d.h>
#include <pcl/registration/gicp.h>
#include <pcl/registration/icp.h>
#include <pcl/search/kdtree.h>

namespace PhPcl {

namespace {

using Xyz = pcl::PointCloud<pcl::PointXYZ>;
using WithNormals = pcl::PointCloud<pcl::PointNormal>;

Xyz::Ptr positionsOf(const PhPointCloud &cloud, float leafSize) {
  const PhPointCloud thinned = voxelDownsample(cloud, leafSize);
  const auto coloured = toPcl(thinned);
  auto out = std::make_shared<Xyz>();
  out->reserve(coloured->size());
  for (const auto &p : *coloured)
    out->emplace_back(p.x, p.y, p.z);
  out->width = static_cast<uint32_t>(out->size());
  out->height = 1;
  out->is_dense = true;
  return out;
}

// Normals from the points around each, as far out as a few leaves (or the
// matching distance, with nothing thinned).
WithNormals::Ptr withNormals(const Xyz::Ptr &points, float radius) {
  pcl::NormalEstimation<pcl::PointXYZ, pcl::Normal> estimate;
  estimate.setInputCloud(points);
  estimate.setSearchMethod(std::make_shared<pcl::search::KdTree<pcl::PointXYZ>>());
  estimate.setRadiusSearch(radius);
  pcl::PointCloud<pcl::Normal> normals;
  estimate.compute(normals);
  auto out = std::make_shared<WithNormals>();
  out->reserve(points->size());
  for (size_t i = 0; i < points->size(); ++i) {
    const auto &n = normals[i];
    // A point too alone for a normal cannot say which way a surface goes.
    if (!std::isfinite(n.normal_x))
      continue;
    pcl::PointNormal p;
    p.x = (*points)[i].x;
    p.y = (*points)[i].y;
    p.z = (*points)[i].z;
    p.normal_x = n.normal_x;
    p.normal_y = n.normal_y;
    p.normal_z = n.normal_z;
    p.curvature = n.curvature;
    out->push_back(p);
  }
  out->width = static_cast<uint32_t>(out->size());
  out->height = 1;
  out->is_dense = true;
  return out;
}

template <typename Icp, typename Cloud>
Alignment run(Icp &icp, const Cloud &shape, const Cloud &scan,
              const PhMatrix4f &guess, const AlignSettings &settings) {
  icp.setInputSource(shape);
  icp.setInputTarget(scan);
  icp.setMaxCorrespondenceDistance(settings.maxDistance);
  icp.setMaximumIterations(settings.iterations);
  icp.setTransformationEpsilon(static_cast<double>(settings.tolerance) *
                               settings.tolerance);
  typename Icp::PointCloudSource placed;
  icp.align(placed, guess.toEigen());
  Alignment answer;
  answer.converged = icp.hasConverged();
  answer.transform = PhMatrix4f(icp.getFinalTransformation());
  // PCL's fitness is the mean squared distance of the matched points.
  answer.error = std::sqrt(std::max(icp.getFitnessScore(settings.maxDistance),
                                    0.0));
  return answer;
}

} // namespace

namespace {

Alignment alignOnce(const PhPointCloud &shape, const PhPointCloud &scan,
                    const PhMatrix4f &guess, const AlignSettings &settings) {
  const auto from = positionsOf(shape, settings.leafSize);
  const auto to = positionsOf(scan, settings.leafSize);
  if (from->size() < 3 || to->size() < 3)
    return {};
  switch (settings.method) {
  case AlignMethod::PointToPlane: {
    const float radius = settings.leafSize > 0.0f ? 3.0f * settings.leafSize
                                                  : settings.maxDistance;
    const auto a = withNormals(from, radius);
    const auto b = withNormals(to, radius);
    if (a->size() < 3 || b->size() < 3)
      return {};
    pcl::IterativeClosestPointWithNormals<pcl::PointNormal, pcl::PointNormal>
        icp;
    return run(icp, a, b, guess, settings);
  }
  case AlignMethod::Generalized: {
    pcl::GeneralizedIterativeClosestPoint<pcl::PointXYZ, pcl::PointXYZ> icp;
    return run(icp, from, to, guess, settings);
  }
  case AlignMethod::PointToPoint:
  default: {
    pcl::IterativeClosestPoint<pcl::PointXYZ, pcl::PointXYZ> icp;
    return run(icp, from, to, guess, settings);
  }
  }
}

} // namespace

Alignment align(const PhPointCloud &shape, const PhPointCloud &scan,
                const PhMatrix4f &guess, const AlignSettings &settings) {
  // From far, then close: what is near the shape but not of it (the floor
  // under its feet, a wall behind it) is within the first distance and pulls
  // it aside. Once it is about right, a quarter of that -- no less than a few
  // leaves -- matches only the shape's own surface.
  Alignment coarse = alignOnce(shape, scan, guess, settings);
  if (!coarse.converged)
    return coarse;
  AlignSettings fine = settings;
  fine.maxDistance = std::max(0.25f * settings.maxDistance,
                              settings.leafSize > 0.0f
                                  ? 3.0f * settings.leafSize
                                  : 0.25f * settings.maxDistance);
  if (fine.maxDistance >= settings.maxDistance)
    return coarse;
  const Alignment refined = alignOnce(shape, scan, coarse.transform, fine);
  return refined.converged ? refined : coarse;
}

} // namespace PhPcl
