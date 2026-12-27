#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhGaussianSplatResource;

// Shows a Gaussian splat asset where its node is (PhGaussianSplatDraw3d):
// in the Transparent pass, behind whatever is solid in front of it.
// ⚠️ Its colours were trained to be seen as they are: a tone curve on the
// camera (anything but None) changes them, as it does a photograph's.
class PH_API PhGaussianSplatRendererComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGaussianSplatRendererComponent3d();
  ~PhGaussianSplatRendererComponent3d() override;

  PhGaussianSplatRendererComponent3d(
      const PhGaussianSplatRendererComponent3d &) = delete;
  PhGaussianSplatRendererComponent3d &
  operator=(const PhGaussianSplatRendererComponent3d &) = delete;

  PhRef<PhGaussianSplatResource> splats() const;
  void setSplats(PhRef<PhGaussianSplatResource> splats);
  float splatScale() const;
  void setSplatScale(float scale);
  int shDegree() const;
  void setShDegree(int degree);

  bool drawsInPass(PhRender3dPass pass) const override;
  // While a new order for the camera is on its way to the GPU.
  bool hasLiveContent() const override;
  // The splats onto the GPU and the newest order in, outside any frame.
  void lateUpdateContent() override;
  void render3d(const PhRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  // Of a view's masks alone: they stop no light.
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  float pick(const PhPickContext &context) const override;

protected:
  void onStop() override;
};
