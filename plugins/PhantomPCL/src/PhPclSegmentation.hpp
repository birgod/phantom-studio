#pragma once

#include <core/PhPointCloud.hpp>
#include <core/PhTensor.hpp>
#include <math/PhVector.hpp>

#include <memory>
#include <vector>

// PCL's segmentation and tracking, in the engine's types. Nothing here knows a
// node: each takes a cloud and settings and answers, so it can be checked
// against a scene made up for the purpose.
namespace PhPcl {

// Points split into parts: each part's indices into the cloud given.
using Clusters = std::vector<std::vector<int>>;

// The cloud with each part in a colour of its own (the same for the same
// index every time), and the points in no part grey -- or left out.
PhPointCloud colouredByCluster(const PhPointCloud &cloud,
                               const Clusters &clusters, bool keepRest);

// One row for each part: points, centre x y z, min x y z, max x y z.
std::shared_ptr<PhTensor> clusterTable(const PhPointCloud &cloud,
                                       const Clusters &clusters);

// ── Region growing ─────────────────────────────────────────────────────────
// Neighbours whose normals turn by less than `smoothness` join, and carry on
// growing from where the surface is flat (curvature under `curvature`): a
// box's faces come apart, a ball stays one.
struct RegionGrowingSettings {
  int normalNeighbours = 30;
  int neighbours = 30;
  float smoothness = 3.0f; // degrees
  float curvature = 1.0f;
  int smallest = 50;
  int largest = 1000000;
};
Clusters regionGrowing(const PhPointCloud &cloud,
                       const RegionGrowingSettings &settings);

// ── Supervoxels ────────────────────────────────────────────────────────────
// Voxels of `voxelResolution` grown from seeds `seedResolution` apart into
// patches alike in colour, place and normal (VCCS).
struct SupervoxelSettings {
  float voxelResolution = 0.008f;
  float seedResolution = 0.1f;
  float colourImportance = 0.2f;
  float spatialImportance = 0.4f;
  float normalImportance = 1.0f;
  // Seen from one camera looking down +z: depth makes voxels grow with
  // distance, so the voxels are taken in a space that undoes that.
  bool cameraTransform = true;
};
struct Supervoxels {
  Clusters clusters;      // the cloud's points in each
  PhPointCloud centroids; // one point each, in its mean colour
  // Each pair of patches that touch, by their index: (a, b) with a < b.
  std::vector<std::pair<int, int>> adjacency;
};
Supervoxels supervoxels(const PhPointCloud &cloud,
                        const SupervoxelSettings &settings);

// ── Min-cut ────────────────────────────────────────────────────────────────
// The object around `seed`, cut from the rest along where the points are
// furthest apart: a graph of neighbours, each edge as strong as the points are
// close (`sigma` metres), the points within `radius` of the seed pulled
// towards it by `sourceWeight` and those beyond pushed away.
struct MinCutSettings {
  PhVector3f seed = PhVector3f(0.0f, 0.0f, 0.0f);
  float sigma = 0.25f;
  float radius = 3.0f;
  int neighbours = 14;
  float sourceWeight = 0.8f;
};
struct MinCut {
  std::vector<int> object;
  std::vector<int> rest;
  double flow = 0.0;
};
MinCut minCut(const PhPointCloud &cloud, const MinCutSettings &settings);

// ── Particle filter ────────────────────────────────────────────────────────
// Where a reference shape is in each cloud given, as a turn and a move of it
// from where it was taken: particles of possible poses each move by a little
// at random, and the ones the cloud fits best breed (KLD-adaptive, so it uses
// fewer while it is sure).
struct ParticleTrackerSettings {
  int particles = 600;
  int largestParticles = 1000;
  float leafSize = 0.01f;       // metres; both clouds are thinned to it
  float positionNoise = 0.015f; // metres a step
  float rotationNoise = 5.0f;   // degrees a step
  float fitDistance = 0.01f;    // metres from a point that still fits
  float delta = 0.99f;          // KLD
  float epsilon = 0.2f;         // KLD
  float binSize = 0.1f;         // KLD, in metres and radians
};

class ParticleTracker {
public:
  ParticleTracker();
  ~ParticleTracker();
  ParticleTracker(const ParticleTracker &) = delete;
  ParticleTracker &operator=(const ParticleTracker &) = delete;

  // What to follow, from where it is now: it starts at its own centre.
  void setReference(const PhPointCloud &reference,
                    const ParticleTrackerSettings &settings);
  bool hasReference() const;
  // One step on a new cloud. False with no reference.
  bool track(const PhPointCloud &cloud);

  // The reference's pose in the cloud: where its centre is, and how it has
  // turned since it was taken.
  PhVector3f position() const;
  PhVector3f rotationDegreesYXZ() const;
  // The reference where it was found, and the particles' positions.
  PhPointCloud placedReference() const;
  PhPointCloud particles() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

} // namespace PhPcl
