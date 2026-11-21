#pragma once

#include "core/PhColor.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhPointCloud.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>

// A surface as the distance to it: a truncated signed distance field (TSDF),
// kept only in the voxels near the surface. Each measurement is a point a
// sensor saw along a ray from where it stood: the voxels the ray passes just
// before the point are in front of the surface (positive), those just after
// it behind (negative), each by how far. Many measurements average out one
// reading's noise, and the surface is where the average crosses zero -- a
// smooth skin over what a cloud of points only scatters around.
//
// Voxels are those of PhVoxelGrid: (i, j, k) spans [i, i + 1) * size on x
// and so on; a voxel's value is at its centre.
class PH_API PhTsdfVolume {
public:
  // `truncation`: how far either side of a measured point voxels are
  // updated, in metres; 0 is three voxels.
  explicit PhTsdfVolume(float voxelSize = 0.05f, float truncation = 0.0f);

  float voxelSize() const { return _size; }
  float truncation() const { return _truncation; }
  // Empties the volume: what is in it was measured on the old voxels.
  void setVoxelSize(float metres, float truncation = 0.0f);

  void clear();
  size_t size() const { return _voxels.size(); }
  bool empty() const { return _voxels.empty(); }

  // `points` as a sensor at its own origin saw them, each along the ray from
  // there; `sensorToVolume` puts the sensor in the volume. Points without a
  // reading (zero, or not finite) are skipped.
  void integrate(const PhPointCloud &points, const PhMatrix4f &sensorToVolume);

  struct Sample {
    float distance = 0.0f; // metres, positive in front of the surface
    float weight = 0.0f;   // what the average stands on: less behind
    uint32_t seen = 0;     // how many measurements
    PhColor color = PhColor::White;
  };
  // The voxel holding `point`, if anything was measured there.
  std::optional<Sample> sampleAt(const PhVector3f &point) const;

  // The zero crossing as triangles (Surface Nets: a vertex per cube of eight
  // voxels the surface passes through, joined across every edge it crosses),
  // facing out towards where the sensors stood, with normals and the
  // measured colours. Only voxels measured at least `minSeen` times take
  // part, so a lone reading makes no surface.
  PhMesh3d mesh(uint32_t minSeen = 1) const;

private:
  struct Voxel {
    float distance = 0.0f;
    float weight = 0.0f;
    uint32_t seen = 0;
    float r = 0.0f, g = 0.0f, b = 0.0f;
  };
  float _size;
  float _truncation;
  std::unordered_map<uint64_t, Voxel> _voxels;
};
