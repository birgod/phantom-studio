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

bool phUsdPose(const Eigen::Matrix4d &matrix, PhUsdPose &out) {
  out.position = PhVector3f(static_cast<float>(matrix(0, 3)),
                            static_cast<float>(matrix(1, 3)),
                            static_cast<float>(matrix(2, 3)));
  Eigen::Matrix3d axes = matrix.topLeftCorner<3, 3>();
  Eigen::Vector3d scale = axes.colwise().norm();
  for (int i = 0; i < 3; ++i)
    if (scale[i] > 0.0)
      axes.col(i) /= scale[i];
  if (axes.determinant() < 0.0) {
    scale.x() = -scale.x();
    axes.col(0) = -axes.col(0);
  }
  out.scale = PhVector3f(Eigen::Vector3f(scale.cast<float>()));
  if (scale.isZero(0.0))
    return true;

  Eigen::Matrix3d rotation = axes;
  bool square = true;
  if (!(axes.transpose() * axes).isIdentity(1e-6)) {
    const Eigen::JacobiSVD<Eigen::Matrix3d> svd(axes, Eigen::ComputeFullU |
                                                          Eigen::ComputeFullV);
    rotation = svd.matrixU() * svd.matrixV().transpose();
    if (rotation.determinant() < 0.0) {
      // Only of a transform that flattens, whose lost axis is free.
      Eigen::Matrix3d u = svd.matrixU();
      u.col(2) = -u.col(2);
      rotation = u * svd.matrixV().transpose();
    }
    square =
        scale.cwiseAbs().minCoeff() == 0.0 || axes.isApprox(rotation, 1e-3);
  }
  out.rotation = PhQuaternionf(Eigen::Quaternionf(
      Eigen::Quaterniond(rotation).normalized().cast<float>()));
  return square;
}
