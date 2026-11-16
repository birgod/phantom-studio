#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// What relates two pictures of the same places, from pairs of where each place
// is in each (a tensor with a row for each: x, y in the first, x, y in the
// second, as Match Features gives): the fundamental matrix F, with
// q^T F p = 0 for a place at p in the first and q in the second. Found by
// RANSAC over the 8-point method with the pixels normalized, and measured by
// the Sampson distance, so some pairs may be wrong; those that agree to within
// `tolerance` pixels come out as `inliers`, in the same layout.
//
// `flat` says when the places lie on one plane: a homography fits them as
// well, and F then says nothing of depth.
class PH_API PhFundamentalMatrixNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFundamentalMatrixNode();
  ~PhFundamentalMatrixNode() override;

  float getTolerance() const;
  void setTolerance(float pixels);
  int getAttempts() const;
  void setAttempts(int attempts);

  void process() override;
};
