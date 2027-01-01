#pragma once

#include "math/PhVector.hpp"

#include <Eigen/Core>
#include <ImathMatrix.h>
#include <ImathVec.h>

// From a file's own axes and unit to metres with Y up.
struct PhAlembicFrame {
  bool isZUp = false;
  double scale = 1.0;

  // Which way, in the engine's frame: mirrored through its depth axis, as
  // ph3dMirrorDepth does it.
  PhVector3f way(const Imath::V3f &v) const {
    return isZUp ? PhVector3f(v.x, v.z, v.y) : PhVector3f(v.x, v.y, -v.z);
  }
  PhVector3f place(const Imath::V3f &v) const {
    return way(v) * static_cast<float>(scale);
  }
  // A transform of the file's, whose vectors are rows; not mirrored yet.
  Eigen::Matrix4d transform(const Imath::M44d &matrix) const {
    Eigen::Matrix4d out;
    for (int row = 0; row < 4; ++row)
      for (int column = 0; column < 4; ++column)
        out(row, column) = matrix[column][row];
    // The frame changed on both sides leaves the unit in the translation alone.
    out.block<3, 1>(0, 3) *= scale;
    return isZUp ? Eigen::Matrix4d(turn() * out * turn().transpose()) : out;
  }
  // What a camera is turned by at its node, to look along the frame's -Z where
  // it looked along the file's.
  Eigen::Matrix4d looking() const {
    return isZUp ? turn() : Eigen::Matrix4d(Eigen::Matrix4d::Identity());
  }

private:
  // Z up onto Y.
  static Eigen::Matrix4d turn() {
    Eigen::Matrix4d turn = Eigen::Matrix4d::Zero();
    turn(0, 0) = 1.0;
    turn(1, 2) = 1.0;
    turn(2, 1) = -1.0;
    turn(3, 3) = 1.0;
    return turn;
  }
};
