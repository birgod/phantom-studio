#include "core/PhGaussianSplats.hpp"

#include <algorithm>
#include <cstring>

PhAABB PhGaussianSplats::bounds() const {
  PhAABB box;
  for (const PhGaussianSplat &splat : splats)
    box.expand(splat.position);
  return box;
}

void PhGaussianSplats::mirrorDepth() {
  for (PhGaussianSplat &splat : splats) {
    splat.position =
        PhVector3f(splat.position.x(), splat.position.y(), -splat.position.z());
    // M R M with M = diag(1, 1, -1): turns about x and y run the other way,
    // about z the same.
    const PhQuaternionf &q = splat.rotation;
    splat.rotation = PhQuaternionf(q.w(), -q.x(), -q.y(), q.z());
  }
  // Real spherical harmonics odd in z change sign: of degree 1 the z term,
  // of 2 yz and xz, of 3 xyz, z(5z^2 - 3) and z(x^2 - y^2).
  static constexpr int kOddInZ[] = {1, 4, 6, 9, 11, 13};
  const int rest = restCoefficients(shDegree);
  if (rest == 0)
    return;
  for (size_t s = 0; s < splats.size(); ++s)
    for (const int k : kOddInZ)
      if (k < rest)
        for (int c = 0; c < 3; ++c)
          sh[(s * rest + k) * 3 + c] = -sh[(s * rest + k) * 3 + c];
}

void phSortBackToFront(const std::vector<PhVector3f> &centres,
                       const PhVector3f &away, std::vector<uint32_t> &order) {
  const size_t count = centres.size();
  // A float's bits as an unsigned that orders as the float does, flipped so
  // the farthest (largest depth) comes first.
  std::vector<uint32_t> keys(count);
  const Eigen::Vector3f d = away.toEigen();
  for (size_t i = 0; i < count; ++i) {
    const float depth = d.dot(centres[i].toEigen());
    uint32_t bits;
    std::memcpy(&bits, &depth, 4);
    bits = bits & 0x80000000u ? ~bits : bits | 0x80000000u;
    keys[i] = ~bits;
  }
  order.resize(count);
  for (size_t i = 0; i < count; ++i)
    order[i] = static_cast<uint32_t>(i);
  // Least significant 16 bits, then the most: two stable counting passes.
  std::vector<uint32_t> scratch(count);
  std::vector<uint32_t> counts(1 << 16);
  for (const int shift : {0, 16}) {
    std::ranges::fill(counts, 0u);
    for (const uint32_t i : order)
      ++counts[(keys[i] >> shift) & 0xffff];
    uint32_t sum = 0;
    for (uint32_t &c : counts) {
      const uint32_t here = c;
      c = sum;
      sum += here;
    }
    for (const uint32_t i : order)
      scratch[counts[(keys[i] >> shift) & 0xffff]++] = i;
    order.swap(scratch);
  }
}
