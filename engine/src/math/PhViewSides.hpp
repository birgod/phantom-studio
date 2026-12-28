#pragma once

#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"

#include <array>
#include <cmath>

// Which boxes a picture made by a view-projection matrix cannot have anything
// of: past one of its four sides, or behind the eye. ⚠️ Not those too near or
// too far, as the pipelines cut nothing there: they press the depth flat.
class PhViewSides {
public:
  explicit PhViewSides(const PhMatrix4f &viewProjection) {
    const Eigen::Matrix4f m = viewProjection.toEigen();
    const Eigen::RowVector4f w = m.row(3);
    const Eigen::RowVector4f planes[] = {w + m.row(0), w - m.row(0),
                                         w + m.row(1), w - m.row(1), w};
    for (size_t i = 0; i < _sides.size(); ++i) {
      _sides[i].inwards = planes[i].head<3>().transpose();
      _sides[i].offset = planes[i](3);
    }
  }

  // False only where nothing in it can be seen; true for a box that is not
  // valid, of which nothing is known.
  bool mayShow(const PhAABB &box) const {
    if (!box.isValid())
      return true;
    const Eigen::Vector3f middle =
        (box.min.toEigen() + box.max.toEigen()) * 0.5f;
    const Eigen::Vector3f half = (box.max.toEigen() - box.min.toEigen()) * 0.5f;
    for (const Side &side : _sides) {
      const Eigen::Vector3f across = side.inwards.cwiseAbs();
      const float reach = across.dot(half);
      const float inside = side.inwards.dot(middle) + side.offset + reach;
      // What is on the edge stays: the vertices are rounded otherwise.
      const float slack = 1e-5f * (across.dot(middle.cwiseAbs()) +
                                   std::abs(side.offset) + reach);
      if (inside < -slack)
        return false;
    }
    return true;
  }

  // True only where all of it is within the five. False for one that is not
  // valid.
  bool showsAll(const PhAABB &box) const {
    if (!box.isValid())
      return false;
    const Eigen::Vector3f middle =
        (box.min.toEigen() + box.max.toEigen()) * 0.5f;
    const Eigen::Vector3f half = (box.max.toEigen() - box.min.toEigen()) * 0.5f;
    for (const Side &side : _sides)
      if (side.inwards.dot(middle) + side.offset <
          side.inwards.cwiseAbs().dot(half))
        return false;
    return true;
  }

private:
  struct Side {
    Eigen::Vector3f inwards = Eigen::Vector3f::Zero();
    float offset = 0.0f;
  };
  std::array<Side, 5> _sides;
};
