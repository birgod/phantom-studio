#pragma once

#include <math/PhCameraIntrinsics.hpp>
#include <math/PhMatrix.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhTransform.hpp>
#include <math/PhVector.hpp>

#include <openxr/openxr.h>

// OpenXR's space is right-handed: +x right, +y up, -z ahead. Phantom's is its
// mirror along z, so the two share right and up and "ahead" -- the same mirror
// a model file goes through (ph3dMirrorDepth), and what a view in one looks
// like in the other is what it looks like.
inline PhVector3f phXrToScene(const XrVector3f &p) {
  return PhVector3f(p.x, p.y, -p.z);
}

inline PhQuaternionf phXrToScene(const XrQuaternionf &q) {
  return PhQuaternionf(q.w, -q.x, -q.y, q.z);
}

inline PhMatrix4f phXrToScene(const XrPosef &pose) {
  return PhTransformf(phXrToScene(pose.position), phXrToScene(pose.orientation))
      .toMatrix();
}

// The lens that shows what a view's four angles take in, on a picture of this
// size. A headset's two views are off-centre, and mirror each other.
inline PhCameraIntrinsics phXrLensOf(const XrFovf &fov, int width, int height) {
  const float left = std::tan(fov.angleLeft);
  const float right = std::tan(fov.angleRight);
  const float up = std::tan(fov.angleUp);
  const float down = std::tan(fov.angleDown);
  PhCameraIntrinsics lens;
  lens.width = width;
  lens.height = height;
  lens.fx = static_cast<float>(width) / (right - left);
  lens.fy = static_cast<float>(height) / (up - down);
  // A picture's edge is half a pixel out from its outermost pixel's centre.
  lens.cx = -left * lens.fx - 0.5f;
  lens.cy = up * lens.fy - 0.5f;
  return lens;
}
