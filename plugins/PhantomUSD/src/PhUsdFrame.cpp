#include "PhUsdFrame.hpp"

#include <Eigen/Dense>

using namespace pxr;

namespace {

// The stage's Z up onto Y.
Eigen::Matrix4d turnedUp() {
  Eigen::Matrix4d turn = Eigen::Matrix4d::Zero();
  turn(0, 0) = 1.0;
  turn(1, 2) = 1.0;
  turn(2, 1) = -1.0;
  turn(3, 3) = 1.0;
  return turn;
}

} // namespace

Eigen::Matrix4d PhUsdFrame::transform(const GfMatrix4d &matrix) const {
  Eigen::Matrix4d out;
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      out(row, column) = matrix[column][row];
  // The frame changed on both sides leaves the unit in the translation alone.
  out.block<3, 1>(0, 3) *= _scale;
  if (_zUp) {
    const Eigen::Matrix4d turn = turnedUp();
    out = turn * out * turn.transpose();
  }
  return out;
}

Eigen::Matrix4d PhUsdFrame::looking() const {
  return _zUp ? turnedUp() : Eigen::Matrix4d(Eigen::Matrix4d::Identity());
}
