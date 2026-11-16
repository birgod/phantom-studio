#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuPipeline;

class PH_API PhGridRendererComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGridRendererComponent3d();
  ~PhGridRendererComponent3d() override;

  PhGridRendererComponent3d(const PhGridRendererComponent3d &) = delete;
  PhGridRendererComponent3d &
  operator=(const PhGridRendererComponent3d &) = delete;

  void setNearFade(float dist);
  float getNearFade() const;
  void setFarFade(float dist);
  float getFarFade() const;

  // Grid plane: 0 = XZ ground (default), 1 = XY, 2 = YZ. Used to align the grid
  // to axis-locked orthographic views.
  void setPlane(int mode);
  int getPlane() const;

  // Axis-aligned (an ortho axis view): show a finer grid for reading off
  // measurements. Free/perspective views use a coarser grid instead.
  void setAxisAligned(bool aligned);
  bool getAxisAligned() const;

  void render3d(const PhRender3dContext &context) override;

  // The grid is a reference marking, not a lit surface: its colours are chosen
  // for how they read on screen, so it draws after tone mapping. It still tests
  // depth there, so geometry hides the lines behind it.
  bool drawsInPass(PhRender3dPass pass) const override {
    return pass == PhRender3dPass::Overlay;
  }

protected:
  void onStart() override;
  void onStop() override;

private:
  PhGpuPipeline *ensurePipeline(PhGpuTextureFormat format);
};
