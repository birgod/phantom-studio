#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstddef>
#include <vector>

// A point a path goes through.
struct PhSplinePoint3d {
  PhVector3f position{0.0f, 0.0f, 0.0f};
  PhVector3f up{0.0f, 1.0f, 0.0f};
  // How large what is put on the path is here.
  float size = 1.0f;
  // The path turns here at once rather than going round.
  bool corner = false;
  bool operator==(const PhSplinePoint3d &) const = default;
};

struct PhSplineShape3d {
  std::vector<PhSplinePoint3d> points;
  // From the last point back to the first.
  bool closed = false;
  // What is on it keeps to its points' up; else it turns only as the path
  // does, from the first point's up on: upside down in a loop, and never over
  // at once where the path goes straight up.
  bool upright = true;
  bool operator==(const PhSplineShape3d &) const = default;
};

// Somewhere on a path: right, up and front are each of length one and square to
// one another, as a node's +X, +Y and +Z.
struct PhSplinePlace3d {
  PhVector3f position{0.0f, 0.0f, 0.0f};
  PhVector3f right{1.0f, 0.0f, 0.0f};
  PhVector3f up{0.0f, 1.0f, 0.0f};
  PhVector3f front{0.0f, 0.0f, 1.0f};
  float size = 1.0f;
  float growth = 0.0f; // of the size, for each metre on
};

// A smooth line through points, measured: a place on it is asked for by how far
// along it is, so what goes along it goes evenly however far apart its points
// are. It does not change once it is made.
class PH_API PhSplinePath3d {
public:
  explicit PhSplinePath3d(PhSplineShape3d shape);

  const PhSplineShape3d &shape() const { return _shape; }
  // Fewer than two points in different places make none.
  bool isValid() const { return length() > 0.0f; }
  bool isClosed() const { return _shape.closed; }
  float length() const {
    return _samples.empty() ? 0.0f : _samples.back().distance;
  }

  // Not beyond its ends. Where it turns at a corner there are two of these,
  // and `before` asks for the one it comes in with. Only when it isValid().
  PhSplinePlace3d at(float distance, bool before = false) const;

  // How far along the corners are, but for its ends; 0 is one of them where a
  // closed path has one.
  const std::vector<float> &corners() const { return _corners; }
  // Close enough together to draw it by.
  std::vector<PhVector3f> polyline() const;

private:
  struct Sample {
    int segment;
    float t;
    float distance;
    float speed; // metres for each whole t
    PhVector3f position, up, front;
  };
  void stand();

  PhSplineShape3d _shape;
  // From each point to the next, a Bezier curve's handles. Position and size in
  // one, so that both go as smoothly.
  std::vector<std::array<PhVector4f, 6>> _segments;
  std::vector<PhVector3f> _ups; // of the points
  std::vector<Sample> _samples;
  std::vector<float> _corners;
};
