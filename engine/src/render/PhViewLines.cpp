#include "render/PhViewLines.hpp"

#include <cmath>

#include <Eigen/Dense>

std::optional<PhViewLines> phViewLines(const PhMatrix4f &viewProjection,
                                       const PhVector3f &eye) {
  const Eigen::Matrix4d matrix = viewProjection.toEigen().cast<double>();
  const Eigen::Vector3d w = matrix.row(3).head<3>();
  PhViewLines lines;
  lines.perspective = w.norm() > 1e-6;
  const Eigen::Vector3d ahead =
      lines.perspective ? w : Eigen::Vector3d(matrix.row(2).head<3>());
  if (!(ahead.norm() > 1e-12))
    return std::nullopt;
  lines.ahead = ahead.normalized();

  // From (x, y, 1) in units of depth, or from (x - the eye's, y - the eye's,
  // metres).
  Eigen::Matrix3d axes;
  axes << matrix.row(0).head<3>(), matrix.row(1).head<3>(),
      lines.ahead.transpose();
  if (lines.perspective)
    axes.topRows<2>() /= w.norm();
  if (std::abs(axes.determinant()) < 1e-18)
    return std::nullopt;
  const Eigen::Matrix3d back = axes.inverse();

  if (lines.perspective) {
    lines.along = back;
  } else {
    const Eigen::Vector2d middle =
        (matrix * eye.toEigen().cast<double>().homogeneous()).head<2>();
    lines.start.leftCols<2>() = back.leftCols<2>();
    lines.start.col(2) = -back.leftCols<2>() * middle;
    lines.along.col(2) = back.col(2);
  }
  return lines;
}

void phPointsFromEye(float (&rows)[3][4], const PhMatrix4f &viewProjection,
                     const PhVector3f &eye) {
  constexpr int kRows[] = {0, 1, 3};
  for (int row = 0; row < 3; ++row) {
    double sum = viewProjection(kRows[row], 3);
    for (int column = 0; column < 3; ++column) {
      rows[row][column] = viewProjection(kRows[row], column);
      sum += static_cast<double>(rows[row][column]) * eye[column];
    }
    rows[row][3] = static_cast<float>(sum);
  }
}
