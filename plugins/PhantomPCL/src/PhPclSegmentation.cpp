#include "PhPclSegmentation.hpp"

#include <cv/PhObjectMap.hpp>
#include <math/PhQuaternion.hpp>
#include "PhPclPointCloud.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <pcl/common/centroid.h>
#include <pcl/common/transforms.h>
#include <pcl/features/normal_3d.h>
#include <pcl/filters/approximate_voxel_grid.h>
#include <pcl/search/kdtree.h>
#include <pcl/search/octree.h>
#include <pcl/segmentation/min_cut_segmentation.h>
#include <pcl/segmentation/region_growing.h>
#include <pcl/segmentation/supervoxel_clustering.h>
#include <pcl/tracking/approx_nearest_pair_point_cloud_coherence.h>
#include <pcl/tracking/distance_coherence.h>
#include <pcl/tracking/kld_adaptive_particle_filter_omp.h>
#include <pcl/tracking/tracking.h>

namespace PhPcl {

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

std::vector<PhVector3f> positionsOf(const PhPointCloud &cloud) {
  std::vector<PhVector3f> out;
  out.reserve(cloud.getPointCount());
  PhVector3f p;
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i)
    out.push_back(cloud.readPosition(i, p) ? p : PhVector3f(0.0f, 0.0f, 0.0f));
  return out;
}

pcl::PointCloud<pcl::PointXYZ>::Ptr toPclXyz(const PhPointCloud &cloud) {
  auto out = std::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
  out->reserve(cloud.getPointCount());
  for (const PhVector3f &p : positionsOf(cloud))
    out->emplace_back(p.x(), p.y(), p.z());
  out->width = static_cast<uint32_t>(out->size());
  out->height = 1;
  out->is_dense = true;
  return out;
}

PhPointCloud fromPclXyz(const pcl::PointCloud<pcl::PointXYZ> &cloud,
                        const PhColor &colour) {
  std::vector<PhPointCloud::Point> points;
  points.reserve(cloud.size());
  for (const auto &p : cloud) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
      continue;
    PhPointCloud::Point point;
    point.position = PhVector3f(p.x, p.y, p.z);
    point.color = colour;
    points.push_back(point);
  }
  PhPointCloud out;
  out.setPoints(points);
  return out;
}

Clusters fromIndices(const std::vector<pcl::PointIndices> &found) {
  Clusters clusters;
  clusters.reserve(found.size());
  for (const auto &indices : found)
    clusters.emplace_back(indices.indices.begin(), indices.indices.end());
  return clusters;
}

PhColor colourOf(size_t index) {
  uint8_t rgb[3];
  phObjectColour(static_cast<int>(index) + 1, rgb);
  return PhColor(rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, 1.0f);
}

} // namespace

PhPointCloud colouredByCluster(const PhPointCloud &cloud,
                               const Clusters &clusters, bool keepRest) {
  const std::vector<PhVector3f> positions = positionsOf(cloud);
  std::vector<int> partOf(positions.size(), -1);
  for (size_t c = 0; c < clusters.size(); ++c)
    for (const int i : clusters[c])
      if (i >= 0 && static_cast<size_t>(i) < partOf.size())
        partOf[static_cast<size_t>(i)] = static_cast<int>(c);
  std::vector<PhPointCloud::Point> points;
  points.reserve(positions.size());
  for (size_t i = 0; i < positions.size(); ++i) {
    if (partOf[i] < 0 && !keepRest)
      continue;
    PhPointCloud::Point point;
    point.position = positions[i];
    point.color = partOf[i] < 0 ? PhColor(0.45f, 0.45f, 0.45f, 1.0f)
                                : colourOf(static_cast<size_t>(partOf[i]));
    point.intensity = partOf[i] < 0 ? 0.25f : 1.0f;
    points.push_back(point);
  }
  PhPointCloud out;
  out.setPoints(points);
  out.setFrameId(cloud.getFrameId());
  out.setTimestampNs(cloud.getTimestampNs());
  out.setSensorToLocal(cloud.getSensorToLocal());
  return out;
}

std::shared_ptr<PhTensor> clusterTable(const PhPointCloud &cloud,
                                       const Clusters &clusters) {
  if (clusters.empty())
    return nullptr;
  constexpr int64_t kColumns = 10;
  const std::vector<PhVector3f> positions = positionsOf(cloud);
  std::vector<float> values;
  values.reserve(clusters.size() * kColumns);
  for (const auto &cluster : clusters) {
    Eigen::Vector3f sum = Eigen::Vector3f::Zero();
    Eigen::Vector3f low = Eigen::Vector3f::Constant(0.0f);
    Eigen::Vector3f high = Eigen::Vector3f::Constant(0.0f);
    int count = 0;
    for (const int i : cluster) {
      if (i < 0 || static_cast<size_t>(i) >= positions.size())
        continue;
      const PhVector3f &p = positions[static_cast<size_t>(i)];
      const Eigen::Vector3f v(p.x(), p.y(), p.z());
      low = count ? low.cwiseMin(v) : v;
      high = count ? high.cwiseMax(v) : v;
      sum += v;
      ++count;
    }
    const Eigen::Vector3f centre =
        count ? Eigen::Vector3f(sum / static_cast<float>(count))
              : Eigen::Vector3f::Zero();
    values.insert(values.end(), {static_cast<float>(count), centre.x(),
                                 centre.y(), centre.z(), low.x(), low.y(),
                                 low.z(), high.x(), high.y(), high.z()});
  }
  return PhTensor::fromFloats({static_cast<int64_t>(clusters.size()), kColumns},
                              values.data());
}

Clusters regionGrowing(const PhPointCloud &cloud,
                       const RegionGrowingSettings &settings) {
  const auto input = toPclXyz(cloud);
  if (input->size() < 3)
    return {};
  auto tree = std::make_shared<pcl::search::KdTree<pcl::PointXYZ>>();
  auto normals = std::make_shared<pcl::PointCloud<pcl::Normal>>();
  pcl::NormalEstimation<pcl::PointXYZ, pcl::Normal> estimation;
  estimation.setSearchMethod(tree);
  estimation.setInputCloud(input);
  estimation.setKSearch(std::max(3, settings.normalNeighbours));
  estimation.compute(*normals);

  pcl::RegionGrowing<pcl::PointXYZ, pcl::Normal> growing;
  growing.setMinClusterSize(std::max(1, settings.smallest));
  growing.setMaxClusterSize(std::max(settings.smallest, settings.largest));
  growing.setSearchMethod(tree);
  growing.setNumberOfNeighbours(std::max(1, settings.neighbours));
  growing.setInputCloud(input);
  growing.setInputNormals(normals);
  growing.setSmoothnessThreshold(settings.smoothness * kDegree);
  growing.setCurvatureThreshold(settings.curvature);
  std::vector<pcl::PointIndices> found;
  growing.extract(found);
  return fromIndices(found);
}

Supervoxels supervoxels(const PhPointCloud &cloud,
                        const SupervoxelSettings &settings) {
  Supervoxels result;
  const auto rgb = toPcl(cloud);
  if (rgb->empty() || !(settings.voxelResolution > 0.0f) ||
      !(settings.seedResolution > 0.0f))
    return result;
  auto input = std::make_shared<pcl::PointCloud<pcl::PointXYZRGBA>>();
  pcl::copyPointCloud(*rgb, *input);

  pcl::SupervoxelClustering<pcl::PointXYZRGBA> clustering(
      settings.voxelResolution, settings.seedResolution);
  clustering.setUseSingleCameraTransform(settings.cameraTransform);
  clustering.setInputCloud(input);
  clustering.setColorImportance(settings.colourImportance);
  clustering.setSpatialImportance(settings.spatialImportance);
  clustering.setNormalImportance(settings.normalImportance);
  std::map<std::uint32_t, pcl::Supervoxel<pcl::PointXYZRGBA>::Ptr> found;
  clustering.extract(found);

  // Labels are numbered from 1 with gaps; the parts are those in order.
  std::map<std::uint32_t, int> indexOf;
  std::vector<PhPointCloud::Point> centres;
  for (const auto &[label, supervoxel] : found) {
    indexOf[label] = static_cast<int>(indexOf.size());
    PhPointCloud::Point centre;
    const auto &c = supervoxel->centroid_;
    centre.position = PhVector3f(c.x, c.y, c.z);
    centre.color = PhColor(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1.0f);
    centre.intensity = 1.0f;
    centres.push_back(centre);
  }
  result.centroids.setPoints(centres);
  result.clusters.resize(indexOf.size());
  const auto labelled = clustering.getLabeledCloud();
  for (size_t i = 0; i < labelled->size(); ++i) {
    const auto at = indexOf.find((*labelled)[i].label);
    if (at != indexOf.end())
      result.clusters[static_cast<size_t>(at->second)].push_back(
          static_cast<int>(i));
  }
  std::multimap<std::uint32_t, std::uint32_t> adjacency;
  clustering.getSupervoxelAdjacency(adjacency);
  for (const auto &[a, b] : adjacency) {
    const auto ia = indexOf.find(a), ib = indexOf.find(b);
    if (ia == indexOf.end() || ib == indexOf.end() || ia->second >= ib->second)
      continue;
    result.adjacency.emplace_back(ia->second, ib->second);
  }
  return result;
}

MinCut minCut(const PhPointCloud &cloud, const MinCutSettings &settings) {
  MinCut result;
  const auto input = toPclXyz(cloud);
  if (input->size() < 2)
    return result;
  pcl::MinCutSegmentation<pcl::PointXYZ> segmentation;
  segmentation.setInputCloud(input);
  auto seeds = std::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
  seeds->emplace_back(settings.seed.x(), settings.seed.y(), settings.seed.z());
  segmentation.setForegroundPoints(seeds);
  segmentation.setSigma(std::max(1e-4f, settings.sigma));
  segmentation.setRadius(std::max(1e-4f, settings.radius));
  segmentation.setNumberOfNeighbours(std::max(1, settings.neighbours));
  segmentation.setSourceWeight(settings.sourceWeight);
  std::vector<pcl::PointIndices> parts;
  segmentation.extract(parts);
  // The background first, then the object.
  if (parts.size() >= 2) {
    result.rest.assign(parts[0].indices.begin(), parts[0].indices.end());
    result.object.assign(parts[1].indices.begin(), parts[1].indices.end());
  }
  result.flow = segmentation.getMaxFlow();
  return result;
}

// ── Particle filter ────────────────────────────────────────────────────────

using Particle = pcl::tracking::ParticleXYZRPY;
// The OMP tracker, with or without OpenMP: the plain one never says the cloud
// changed (only the OMP weight() sets changed_), so it neither resamples nor
// updates, and the particles stay where they started.
using Tracker =
    pcl::tracking::KLDAdaptiveParticleFilterOMPTracker<pcl::PointXYZ, Particle>;

struct ParticleTracker::Impl {
  std::shared_ptr<Tracker> tracker;
  pcl::PointCloud<pcl::PointXYZ>::Ptr reference;
  float leafSize = 0.01f;
  Eigen::Affine3f pose = Eigen::Affine3f::Identity();
  bool tracked = false;

  pcl::PointCloud<pcl::PointXYZ>::Ptr
  thin(const pcl::PointCloud<pcl::PointXYZ>::ConstPtr &cloud) const {
    auto out = std::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
    if (!(leafSize > 0.0f)) {
      *out = *cloud;
      return out;
    }
    pcl::ApproximateVoxelGrid<pcl::PointXYZ> grid;
    grid.setLeafSize(leafSize, leafSize, leafSize);
    grid.setInputCloud(cloud);
    grid.filter(*out);
    return out;
  }
};

ParticleTracker::ParticleTracker() : _impl(std::make_unique<Impl>()) {}
ParticleTracker::~ParticleTracker() = default;

void ParticleTracker::setReference(const PhPointCloud &reference,
                                   const ParticleTrackerSettings &settings) {
  _impl->tracker.reset();
  _impl->reference.reset();
  _impl->tracked = false;
  _impl->leafSize = settings.leafSize;
  const auto input = toPclXyz(reference);
  if (input->size() < 3)
    return;

  // Taken about its own centre, and put back there to start.
  Eigen::Vector4f centre;
  pcl::compute3DCentroid(*input, centre);
  Eigen::Affine3f start = Eigen::Affine3f::Identity();
  start.translation() = centre.head<3>();
  auto centred = std::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
  pcl::transformPointCloud(*input, *centred, start.inverse());
  _impl->reference = _impl->thin(centred);
  if (_impl->reference->size() < 3)
    return;

  auto tracker = std::make_shared<Tracker>();
  Particle bin;
  bin.x = bin.y = bin.z = settings.binSize;
  bin.roll = bin.pitch = bin.yaw = settings.binSize;
  tracker->setMaximumParticleNum(
      std::max(settings.particles, settings.largestParticles));
  tracker->setDelta(settings.delta);
  tracker->setEpsilon(settings.epsilon);
  tracker->setBinSize(bin);

  const double move = settings.positionNoise;
  const double turn = settings.rotationNoise * kDegree;
  std::vector<double> step = {move * move, move * move, move * move,
                              turn * turn, turn * turn, turn * turn};
  tracker->setTrans(start);
  tracker->setStepNoiseCovariance(step);
  tracker->setInitialNoiseCovariance(std::vector<double>(6, 0.00001));
  tracker->setInitialNoiseMean(std::vector<double>(6, 0.0));
  tracker->setIterationNum(1);
  tracker->setParticleNum(std::max(1, settings.particles));
  tracker->setResampleLikelihoodThr(0.0);
  tracker->setUseNormal(false);

  auto coherence = std::make_shared<
      pcl::tracking::ApproxNearestPairPointCloudCoherence<pcl::PointXYZ>>();
  coherence->addPointCoherence(
      std::make_shared<pcl::tracking::DistanceCoherence<pcl::PointXYZ>>());
  coherence->setSearchMethod(
      std::make_shared<pcl::search::Octree<pcl::PointXYZ>>(
          std::max(0.001f, settings.fitDistance)));
  coherence->setMaximumDistance(settings.fitDistance);
  tracker->setCloudCoherence(coherence);
  tracker->setReferenceCloud(_impl->reference);

  _impl->tracker = std::move(tracker);
  _impl->pose = start;
}

bool ParticleTracker::hasReference() const {
  return static_cast<bool>(_impl->tracker);
}

bool ParticleTracker::track(const PhPointCloud &cloud) {
  if (!_impl->tracker)
    return false;
  const auto scene = _impl->thin(toPclXyz(cloud));
  if (scene->empty())
    return false;
  _impl->tracker->setInputCloud(scene);
  _impl->tracker->compute();
  _impl->pose = _impl->tracker->toEigenMatrix(_impl->tracker->getResult());
  _impl->tracked = true;
  return true;
}

PhVector3f ParticleTracker::position() const {
  const Eigen::Vector3f t = _impl->pose.translation();
  return PhVector3f(t.x(), t.y(), t.z());
}

PhVector3f ParticleTracker::rotationDegreesYXZ() const {
  const Eigen::Quaternionf q(_impl->pose.rotation());
  const PhQuaternionf turn(q.w(), q.x(), q.y(), q.z());
  const auto euler = turn.toEulerYXZ();
  return PhVector3f(euler.x() / kDegree, euler.y() / kDegree,
                    euler.z() / kDegree);
}

PhPointCloud ParticleTracker::placedReference() const {
  if (!_impl->reference)
    return {};
  pcl::PointCloud<pcl::PointXYZ> placed;
  pcl::transformPointCloud(*_impl->reference, placed, _impl->pose);
  return fromPclXyz(placed, PhColor(0.3f, 0.55f, 1.0f, 1.0f));
}

PhPointCloud ParticleTracker::particles() const {
  if (!_impl->tracker)
    return {};
  const auto states = _impl->tracker->getParticles();
  if (!states)
    return {};
  pcl::PointCloud<pcl::PointXYZ> where;
  where.reserve(states->size());
  for (const Particle &p : *states)
    where.emplace_back(p.x, p.y, p.z);
  return fromPclXyz(where, PhColor(0.98f, 0.39f, 0.28f, 1.0f));
}

} // namespace PhPcl
