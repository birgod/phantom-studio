#pragma once

#include "core/PhColor.hpp"
#include "math/PhAABB.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

// One Gaussian of a splatted scene: a blob of colour whose density falls off
// as exp(-d^T Sigma^-1 d / 2) about its position, Sigma = R S S^T R^T.
struct PhGaussianSplat {
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  // Its standard deviation along its own axes, metres.
  PhVector3f scale = PhVector3f(0.01f, 0.01f, 0.01f);
  PhQuaternionf rotation;
  // rgb: its colour seen from anywhere (the spherical harmonics' constant
  // term, 0.5 + C0 f_dc, in the display's encoding as it was trained);
  // a: its opacity, 0..1.
  PhColor color = PhColor::White;
};

// A Gaussian splatted scene (3D Gaussian Splatting, Kerbl et al. 2023), in
// the scene's axes. Colours may change with the direction they are seen
// from: spherical harmonics up to degree 3, the constant term in each
// splat's colour, the rest here.
class PH_API PhGaussianSplats {
public:
  std::vector<PhGaussianSplat> splats;
  // 0 (one colour from anywhere) to 3.
  int shDegree = 0;
  // Per splat, its higher coefficients: restCoefficients(shDegree) of them,
  // each red, green, blue -- splat by splat, coefficient by coefficient, in
  // the order the 3DGS PLY numbers them (degree by degree, m from -l to l).
  std::vector<float> sh;

  // Coefficients past the constant term of a degree: 0, 3, 8, 15.
  static int restCoefficients(int degree) {
    return (degree + 1) * (degree + 1) - 1;
  }

  size_t size() const { return splats.size(); }
  bool empty() const { return splats.empty(); }
  // Around the splats' centres.
  PhAABB bounds() const;

  // Mirrored in depth (z negated), as a right-handed file comes into the
  // scene's left-handed axes (ph3dMirrorDepth): positions, the turn of each
  // splat, and the coefficients odd in z, so a splat seen from where it was
  // shows the colour it did.
  void mirrorDepth();
};

// `centres` in the order to blend them, farthest along `away` (the way the
// camera looks, in their space) first. A radix sort of their depth: a
// million in some tens of milliseconds.
PH_API void phSortBackToFront(const std::vector<PhVector3f> &centres,
                              const PhVector3f &away,
                              std::vector<uint32_t> &order);
