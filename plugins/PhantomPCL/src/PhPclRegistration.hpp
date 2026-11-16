#pragma once

#include <core/PhPointCloud.hpp>
#include <math/PhMatrix.hpp>

#include <cstdint>

// Where one cloud sits in another, by iterative closest points: a shape (a
// part, a robot, a map) found in a scan, from somewhere near to begin with.
// Nothing here knows a node.
namespace PhPcl {

enum class AlignMethod : uint8_t {
  PointToPoint, // the plain ICP: each point to its nearest
  PointToPlane, // each to the surface through its nearest: fewer steps on walls
  Generalized,  // plane to plane (GICP): steadiest on surfaces seen once
};

struct AlignSettings {
  AlignMethod method = AlignMethod::PointToPoint;
  // Metres both clouds are thinned to first. 0 keeps every point.
  float leafSize = 0.01f;
  // Metres apart two points can be and still be taken for the same place.
  float maxDistance = 0.1f;
  int iterations = 50;
  // Stops once a step moves the shape by less than this, in metres.
  float tolerance = 1e-5f;
};

struct Alignment {
  bool converged = false;
  // Takes the shape's points to where they are in the scan.
  PhMatrix4f transform = PhMatrix4f::Identity();
  // Root mean square, metres, of the matched points' distances.
  double error = 0.0;
};

// Where `shape` is in `scan`, starting from `guess`.
Alignment align(const PhPointCloud &shape, const PhPointCloud &scan,
                const PhMatrix4f &guess, const AlignSettings &settings);

} // namespace PhPcl
