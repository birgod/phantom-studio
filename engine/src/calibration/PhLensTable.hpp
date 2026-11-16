#pragma once

#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

// A zoom lens as it was measured: its optics at points of its zoom and focus,
// and between them what it does in between.
//
// A lens moves as it zooms and focuses. The focal length changes by a factor of
// fifty, the centre wanders, the bending comes and goes, focusing breathes the
// picture in and out, and the point the camera really sees from slides along
// the axis. So each measurement is a point, and any zoom and focus is read off
// them.
//
// Zoom and focus are the lens's own positions, 0 to 1: how far along its ring,
// not what that means. They are what an encoder says, and whether a turn of the
// ring is linear in anything is the table's business, not theirs.

// One measurement, in pixels of the table's frame.
struct PH_API PhLensPoint {
  float zoom = 0.0f;
  float focus = 0.0f;
  float fx = 0.0f;
  float fy = 0.0f;
  float cx = 0.0f;
  float cy = 0.0f;
  // In the order of PhCameraIntrinsics::coeffs.
  std::vector<float> coeffs;
  // How far forward of the camera's node the picture is really seen from, in
  // metres: the entrance pupil, which moves with zoom.
  float nodalOffset = 0.0f;

  bool operator==(const PhLensPoint &) const = default;
};

// One point of a curve read off a position: a focus ring's distance, an iris's
// f-number.
struct PH_API PhLensCurvePoint {
  float at = 0.0f;
  float value = 0.0f;

  bool operator==(const PhLensCurvePoint &) const = default;
};

// What the lens is doing at a position.
struct PhLensState {
  PhCameraIntrinsics intrinsics; // invalid when nothing has been measured
  float nodalOffset = 0.0f;
  float focusDistance = 0.0f; // metres; 0 when not measured
  float aperture = 0.0f;      // f-number; 0 when not measured
};

// Reading between the points. What is interpolated is chosen so the numbers
// move the way the lens does:
//
//   focal length  by its logarithm: a ring turns it by ratios. Across a 46x
//   zoom
//                 a straight line between two samples misses by a lot.
//   distortion    by what it does at the edge of the picture. A coefficient
//                 multiplies a radius in units of the focal length, so the same
//                 bending is a number fifty squared times larger at the long
//                 end, and there it is mostly noise: k1 = -1.7 at 1.8 degrees
//                 is 0.04% at the edge. Between the raw numbers that noise
//                 would be drawn across the whole range.
//
// Along the zoom it is a monotone cubic, which goes through every point without
// overshooting between them; a straight line across the focus, of which there
// are seldom more than a few. Beyond the ends it holds the end.
class PH_API PhLensTable {
public:
  PhLensTable();
  ~PhLensTable();
  PhLensTable(const PhLensTable &);
  PhLensTable &operator=(const PhLensTable &);

  // The picture the points were measured on.
  int width() const;
  int height() const;
  void setFrame(int width, int height);

  PhLensDistortion distortion() const;
  void setDistortion(PhLensDistortion model);

  const std::vector<PhLensPoint> &points() const;
  void setPoints(std::vector<PhLensPoint> points);
  // A point at the same zoom and focus is replaced.
  void addPoint(const PhLensPoint &point);

  const std::vector<PhLensCurvePoint> &focusDistances() const;
  void setFocusDistances(std::vector<PhLensCurvePoint> curve);
  const std::vector<PhLensCurvePoint> &apertures() const;
  void setApertures(std::vector<PhLensCurvePoint> curve);

  PhLensState evaluate(float zoom, float focus, float iris) const;

  bool operator==(const PhLensTable &) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
