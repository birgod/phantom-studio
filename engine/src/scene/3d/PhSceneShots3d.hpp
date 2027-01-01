#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhSceneShot.hpp"

#include <cstdint>
#include <memory>

class PhCameraComponent3d;
class PhScene3d;
struct PhPostEffects;

// Takes PhSceneShots of a scene, as it was drawn last: bent meshes, copies, fur
// and smoke where they are then, pictures of any kind brought back from the
// GPU. What is the same in the next shot is the same object there.
//
// ⚠️ Waits for the GPU, more than once: for a picture that takes its time.
// Under the GPU lock.
class PH_API PhSceneShots3d {
public:
  PhSceneShots3d();
  ~PhSceneShots3d();
  PhSceneShots3d(const PhSceneShots3d &) = delete;
  PhSceneShots3d &operator=(const PhSceneShots3d &) = delete;

  // What `camera` sees through `viewProjection`, which may show more or less
  // than its own, in a picture of this size.
  PhSceneShot take(PhScene3d &scene, const PhCameraComponent3d &camera,
                   const PhMatrix4f &viewProjection, int width, int height,
                   const PhPostEffects &effects);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
