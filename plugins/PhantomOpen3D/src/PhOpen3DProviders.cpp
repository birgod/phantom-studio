#include "PhOpen3DProviders.hpp"

#include <algorithm>
#include <cstring>
#include <numeric>

#include <open3d/geometry/BoundingVolume.h>
#include <open3d/geometry/KDTreeSearchParam.h>
#include <open3d/geometry/PointCloud.h>
#include <open3d/geometry/TriangleMesh.h>
#include <open3d/pipelines/registration/CorrespondenceChecker.h>
#include <open3d/pipelines/registration/FastGlobalRegistration.h>
#include <open3d/pipelines/registration/Feature.h>
#include <open3d/pipelines/registration/Registration.h>
#include <open3d/pipelines/registration/TransformationEstimation.h>
#include <open3d/utility/Random.h>

namespace {

namespace o3d = open3d::geometry;
namespace reg = open3d::pipelines::registration;

constexpr const char *kPoisson = "Open3D Poisson";
constexpr const char *kBallPivoting = "Open3D Ball Pivoting";
constexpr const char *kRansac = "Open3D RANSAC";
constexpr const char *kFastGlobal = "Open3D Fast Global";

o3d::PointCloud cloudOf(const PhPointCloud &points) {
  o3d::PointCloud out;
  const uint32_t count = points.getPointCount();
  out.points_.reserve(count);
  const bool coloured = points.hasAttribute("color");
  if (coloured)
    out.colors_.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f at;
    if (!points.readPosition(i, at))
      continue;
    out.points_.emplace_back(at.x(), at.y(), at.z());
    if (coloured) {
      PhColor colour;
      points.readColor(i, colour);
      out.colors_.emplace_back(colour.r, colour.g, colour.b);
    }
  }
  if (out.colors_.size() != out.points_.size())
    out.colors_.clear();
  return out;
}

// How far apart the points are: the median distance to each one's nearest.
double spacingOf(const o3d::PointCloud &cloud) {
  std::vector<double> nearest = cloud.ComputeNearestNeighborDistance();
  if (nearest.empty())
    return 0.0;
  std::nth_element(nearest.begin(), nearest.begin() + nearest.size() / 2,
                   nearest.end());
  return nearest[nearest.size() / 2];
}

// Each normal turned out. Towards the nearest place the points were seen
// from first; a point no viewpoint faces gets that wrong, so the turns are
// then made to agree along the surface, and the side most of the points first
// faced wins. With no viewpoints, the agreement alone, which may leave the
// whole surface inside out.
void orient(o3d::PointCloud &cloud, const std::vector<PhVector3f> &viewpoints) {
  if (viewpoints.empty()) {
    cloud.OrientNormalsConsistentTangentPlane(15);
    return;
  }
  std::vector<Eigen::Vector3d> from;
  for (const PhVector3f &v : viewpoints)
    from.emplace_back(v.x(), v.y(), v.z());
  for (size_t i = 0; i < cloud.points_.size(); ++i) {
    const Eigen::Vector3d &p = cloud.points_[i];
    const Eigen::Vector3d *best = &from.front();
    for (const Eigen::Vector3d &v : from)
      if ((v - p).squaredNorm() < (*best - p).squaredNorm())
        best = &v;
    if (cloud.normals_[i].dot(*best - p) < 0.0)
      cloud.normals_[i] = -cloud.normals_[i];
  }
  const std::vector<Eigen::Vector3d> faced = cloud.normals_;
  cloud.OrientNormalsConsistentTangentPlane(15);
  size_t agree = 0;
  for (size_t i = 0; i < faced.size(); ++i)
    agree += cloud.normals_[i].dot(faced[i]) > 0.0;
  if (agree * 2 < faced.size())
    for (Eigen::Vector3d &n : cloud.normals_)
      n = -n;
}

PhMesh3d meshOf(o3d::TriangleMesh &mesh) {
  mesh.ComputeVertexNormals();
  const bool coloured = mesh.vertex_colors_.size() == mesh.vertices_.size();
  std::vector<PhMesh3d::Vertex> vertices(mesh.vertices_.size());
  for (size_t i = 0; i < vertices.size(); ++i) {
    PhMesh3d::Vertex &v = vertices[i];
    v.position = PhVector3f(Eigen::Vector3f(mesh.vertices_[i].cast<float>()));
    v.normal =
        PhVector3f(Eigen::Vector3f(mesh.vertex_normals_[i].cast<float>()));
    v.color = coloured ? PhColor(float(mesh.vertex_colors_[i].x()),
                                 float(mesh.vertex_colors_[i].y()),
                                 float(mesh.vertex_colors_[i].z()), 1.0f)
                       : PhColor::White;
    v.texCoord = PhVector2f(0.0f, 0.0f);
  }
  // Open3D's triangles face along (b - a) x (c - a), out of the surface: the
  // engine's front too (clockwise in its left-handed space).
  std::vector<uint32_t> indices;
  indices.reserve(mesh.triangles_.size() * 3);
  for (const Eigen::Vector3i &t : mesh.triangles_)
    for (int k = 0; k < 3; ++k)
      indices.push_back(uint32_t(t[k]));
  PhMesh3d out;
  if (indices.empty())
    return out;
  PhByteArray vertexData(vertices.size() * sizeof(PhMesh3d::Vertex));
  std::memcpy(vertexData.data(), vertices.data(), vertexData.size());
  PhByteArray indexData(indices.size() * sizeof(uint32_t));
  std::memcpy(indexData.data(), indices.data(), indexData.size());
  out.setVertexData(std::move(vertexData), uint32_t(vertices.size()));
  out.setIndexData(std::move(indexData), uint32_t(indices.size()));
  out.addSubMesh({0, uint32_t(indices.size()), 0, 0});
  return out;
}

double option(const std::map<std::string, std::string> &options,
              const char *name, double otherwise) {
  const auto it = options.find(name);
  if (it == options.end())
    return otherwise;
  try {
    return std::stod(it->second);
  } catch (...) {
    return otherwise;
  }
}

} // namespace

std::vector<PhSurfaceMethod> PhOpen3DSurfaceProvider::methods() const {
  return {
      {kPoisson,
       "Screened Poisson: a closed, smooth surface that fills holes; Trim "
       "cuts away what it made up where there were few points."},
      {kBallPivoting,
       "Rolls a ball over the points and joins the ones it rests on: only "
       "where there were points, holes stay holes."},
  };
}

bool PhOpen3DSurfaceProvider::build(const PhPointCloud &points,
                                    const PhSurfaceSettings &settings,
                                    std::stop_token stop, PhMesh3d &out,
                                    std::string &error) {
  o3d::PointCloud cloud = cloudOf(points);
  if (settings.outlierDeviations > 0.0f && cloud.points_.size() > 40)
    cloud = *std::get<0>(cloud.RemoveStatisticalOutliers(
        20, double(settings.outlierDeviations)));
  if (cloud.points_.size() < 10) {
    error = "Too few points for a surface.";
    return false;
  }
  const double spacing = spacingOf(cloud);
  const double radius =
      settings.radius > 0.0f ? double(settings.radius) : 3.0 * spacing;
  if (radius <= 0.0) {
    error = "The points are all in one place.";
    return false;
  }
  cloud.EstimateNormals(o3d::KDTreeSearchParamHybrid(radius, 30));
  orient(cloud, settings.viewpoints);
  if (stop.stop_requested())
    return false;

  std::shared_ptr<o3d::TriangleMesh> mesh;
  if (settings.method == kBallPivoting) {
    const double ball =
        settings.radius > 0.0f ? double(settings.radius) : 1.5 * spacing;
    mesh = o3d::TriangleMesh::CreateFromPointCloudBallPivoting(
        cloud, {ball, 2.0 * ball, 4.0 * ball});
  } else {
    // One thread off x86: its surface extraction guards edges with plain
    // flags, which only x86's ordering of stores keeps two threads from both
    // claiming, and it then stops on a loop that does not close.
#if defined(__x86_64__) || defined(_M_X64)
    constexpr int threads = -1;
#else
    constexpr int threads = 1;
#endif
    std::vector<double> density;
    std::tie(mesh, density) = o3d::TriangleMesh::CreateFromPointCloudPoisson(
        cloud, size_t(std::clamp(settings.depth, 4, 13)), 0.0f, 1.1f, false,
        threads);
    if (stop.stop_requested())
      return false;
    // The least supported of what it made: where no point was.
    if (mesh && settings.trim > 0.0f && !density.empty()) {
      std::vector<double> sorted = density;
      const size_t cut = std::min(
          sorted.size() - 1, size_t(double(settings.trim) * sorted.size()));
      std::nth_element(sorted.begin(), sorted.begin() + cut, sorted.end());
      std::vector<bool> drop(density.size());
      for (size_t i = 0; i < density.size(); ++i)
        drop[i] = density[i] < sorted[cut];
      mesh->RemoveVerticesByMask(drop);
    }
    // Nothing past the points: Poisson closes a surface well beyond them.
    if (mesh) {
      auto box = cloud.GetAxisAlignedBoundingBox();
      box.Scale(1.05, box.GetCenter());
      mesh = mesh->Crop(box);
    }
  }
  if (stop.stop_requested())
    return false;
  if (!mesh || mesh->triangles_.empty()) {
    error = "No surface came out: the points may be too sparse.";
    return false;
  }
  mesh->RemoveUnreferencedVertices();
  out = meshOf(*mesh);
  return out.isValid();
}

std::vector<PhRegistrationMethod>
PhOpen3DRegistrationProvider::methods() const {
  return {
      {kRansac,
       "Tries sets of three matched features until most of the source lands "
       "on the target: sure, and slower with large clouds."},
      {kFastGlobal,
       "Fast Global Registration: weighs every match at once, much faster, "
       "less sure when the clouds overlap little."},
  };
}

bool PhOpen3DRegistrationProvider::align(const PhPointCloud &source,
                                         const PhPointCloud &target,
                                         const PhRegistrationSettings &settings,
                                         std::stop_token stop,
                                         PhRegistration &out,
                                         std::string &error) {
  const double voxel = std::max(double(settings.voxel), 1e-4);
  const o3d::PointCloud fullSource = cloudOf(source);
  const o3d::PointCloud fullTarget = cloudOf(target);
  if (fullSource.points_.size() < 10 || fullTarget.points_.size() < 10) {
    error = "Too few points to align.";
    return false;
  }
  Eigen::Matrix4d transform;
  if (settings.start) {
    // Already about there: drawn in from it at the voxel, within one and a
    // half of it, point to plane. No features, so it is quick.
    transform = settings.start->toEigen().cast<double>();
    auto coarseSource = fullSource.VoxelDownSample(voxel);
    auto coarseTarget = fullTarget.VoxelDownSample(voxel);
    coarseTarget->EstimateNormals(
        o3d::KDTreeSearchParamHybrid(2.0 * voxel, 30));
    transform = reg::RegistrationICP(
                    *coarseSource, *coarseTarget, 1.5 * voxel, transform,
                    reg::TransformationEstimationPointToPlane())
                    .transformation_;
  } else {
    // Seen at the voxel: normals over twice it, features over five times it.
    auto described = [&](const o3d::PointCloud &full) {
      auto thin = full.VoxelDownSample(voxel);
      thin->EstimateNormals(o3d::KDTreeSearchParamHybrid(2.0 * voxel, 30));
      auto features = reg::ComputeFPFHFeature(
          *thin, o3d::KDTreeSearchParamHybrid(5.0 * voxel, 100));
      return std::make_pair(thin, features);
    };
    auto [thinSource, sourceFeatures] = described(fullSource);
    if (stop.stop_requested())
      return false;
    auto [thinTarget, targetFeatures] = described(fullTarget);
    if (stop.stop_requested())
      return false;

    // Random, but the same answer for the same clouds.
    open3d::utility::random::Seed(int(option(settings.options, "seed", 42)));
    reg::RegistrationResult found;
    if (settings.method == kFastGlobal) {
      found = reg::FastGlobalRegistrationBasedOnFeatureMatching(
          *thinSource, *thinTarget, *sourceFeatures, *targetFeatures,
          reg::FastGlobalRegistrationOption(1.4, true, true, 0.5 * voxel));
    } else {
      const double distance = 1.5 * voxel;
      const reg::CorrespondenceCheckerBasedOnEdgeLength lengths(0.9);
      const reg::CorrespondenceCheckerBasedOnDistance near(distance);
      found = reg::RegistrationRANSACBasedOnFeatureMatching(
          *thinSource, *thinTarget, *sourceFeatures, *targetFeatures, true,
          distance, reg::TransformationEstimationPointToPoint(false), 3,
          {std::cref<reg::CorrespondenceChecker>(lengths),
           std::cref<reg::CorrespondenceChecker>(near)},
          reg::RANSACConvergenceCriteria(
              int(option(settings.options, "iterations", 100000)), 0.999));
    }
    if (stop.stop_requested())
      return false;
    transform = found.transformation_;
  }
  if (settings.refine) {
    // Finer than the voxel: on the clouds at half of it, point to plane.
    auto fineSource = fullSource.VoxelDownSample(0.5 * voxel);
    auto fineTarget = fullTarget.VoxelDownSample(0.5 * voxel);
    fineTarget->EstimateNormals(o3d::KDTreeSearchParamHybrid(voxel, 30));
    transform =
        reg::RegistrationICP(*fineSource, *fineTarget, 0.4 * voxel, transform,
                             reg::TransformationEstimationPointToPlane())
            .transformation_;
  }
  if (stop.stop_requested())
    return false;

  // Judged finer than it was found: on the clouds at half the voxel, a
  // point counts within one voxel. A wrong answer still finds neighbours
  // within the 1.5 voxels the search used.
  auto judgeSource = fullSource.VoxelDownSample(0.5 * voxel);
  auto judgeTarget = fullTarget.VoxelDownSample(0.5 * voxel);
  const reg::RegistrationResult judged =
      reg::EvaluateRegistration(*judgeSource, *judgeTarget, voxel, transform);
  out.transform = PhMatrix4f(Eigen::Matrix4f(transform.cast<float>()));
  out.fitness = float(judged.fitness_);
  out.rmse = float(judged.inlier_rmse_);
  // Enough of the source landing on the target, and landing close: a wrong
  // answer can lean much of a shape against some wall, but not tightly.
  out.found =
      judged.fitness_ >= option(settings.options, "minFitness", 0.3) &&
      judged.inlier_rmse_ <= voxel * option(settings.options, "maxRmse", 0.5);
  return true;
}
