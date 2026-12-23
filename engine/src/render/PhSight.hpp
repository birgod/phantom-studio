#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"

// Where a view looks from: its place, or without perspective the way it looks.
struct PhSight {
  Eigen::Vector3f forward;
  bool flat = false;

  explicit PhSight(const PhMatrix4f &viewProjection) {
    const Eigen::Matrix4f vp = viewProjection.toEigen();
    const Eigen::Matrix4f inverse = vp.inverse();
    const auto unproject = [&](float z) {
      const Eigen::Vector4f p = inverse * Eigen::Vector4f(0.0f, 0.0f, z, 1.0f);
      return Eigen::Vector3f(p.head<3>() / p.w());
    };
    forward = (unproject(1.0f) - unproject(0.0f)).normalized();
    flat = vp.row(3).head<3>().norm() < 1e-6f;
  }

  // As shader/sight_order.hlsli reads it.
  void write(float (&to)[4], const PhVector3f &cameraPosition) const {
    const Eigen::Vector3f from = flat ? forward : cameraPosition.toEigen();
    to[0] = from.x();
    to[1] = from.y();
    to[2] = from.z();
    to[3] = flat ? 1.0f : 0.0f;
  }
};
