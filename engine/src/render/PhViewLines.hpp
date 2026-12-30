#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"

#include <optional>

#include <Eigen/Core>

// What is seen at one point of a picture lies on a line, with perspective or
// without: at x and y in -1..1 and so many metres along the view it is
//   start * (x, y, 1) + metres * along * (x, y, 1)
// from the eye.
struct PhViewLines {
  Eigen::Matrix3d start = Eigen::Matrix3d::Zero(); // zero with perspective
  Eigen::Matrix3d along = Eigen::Matrix3d::Zero();
  Eigen::Vector3d ahead = Eigen::Vector3d::Zero(); // the way metres are along
  bool perspective = false;
};

// Nothing for a matrix that shows nothing.
std::optional<PhViewLines> phViewLines(const PhMatrix4f &viewProjection,
                                       const PhVector3f &eye);

// A point from `eye` to x, y and w of a view, by rows, for a shader.
void phPointsFromEye(float (&rows)[3][4], const PhMatrix4f &viewProjection,
                     const PhVector3f &eye);
