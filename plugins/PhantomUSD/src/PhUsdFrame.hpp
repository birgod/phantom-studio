#pragma once

#include "math/PhVector.hpp"

#include <Eigen/Core>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3f.h>

// From a stage's own axes and unit to a right-handed frame with Y up, in
// metres.
class PhUsdFrame {
public:
  PhUsdFrame(bool zUp, double metresPerUnit)
      : _zUp(zUp), _scale(metresPerUnit) {}

  double scale() const { return _scale; }
  // Which way, as long as it was.
  PhVector3f way(const pxr::GfVec3f &v) const {
    return _zUp ? PhVector3f(v[0], v[2], -v[1]) : PhVector3f(v[0], v[1], v[2]);
  }
  PhVector3f place(const pxr::GfVec3f &v) const {
    return way(v) * static_cast<float>(_scale);
  }
  // A transform of the stage's, whose vectors are rows, as one of the frame's.
  Eigen::Matrix4d transform(const pxr::GfMatrix4d &matrix) const;
  // What a camera or a light is turned by at its node, to look along the
  // frame's -Z where it looked along the stage's.
  Eigen::Matrix4d looking() const;

private:
  bool _zUp;
  double _scale;
};
