#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhMask2d.hpp"
#include "PhMatrix.hpp"
#include <memory>

class PhGpuCommandBuffer;

// A drawn polygon shape on a canvas (MadMapper-style surface / mask). Owns a
// PhMask2d outline + a solid fill colour and renders the filled, edge-feathered
// polygon into the canvas content pass (alpha-composited in node order). The
// outline lives in the node's [0,1]^2 local frame, placed by the node
// transform; the fade softens the edge for blending.
class PH_API PhMaskComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaskComponent2d();
  ~PhMaskComponent2d() override;

  PhMaskComponent2d(const PhMaskComponent2d &) = delete;
  PhMaskComponent2d &operator=(const PhMaskComponent2d &) = delete;

  const PhMask2d &mask() const;
  PhMask2d getMask() const;
  void setMask(PhMask2d m);

  PhColor getFillColor() const;
  void setFillColor(const PhColor &c);

  // Flat inspector accessors (the mask object carries the outline + fade).
  PhSplineInterpolation getInterpolation() const;
  void setInterpolation(PhSplineInterpolation i);
  float getFadeWidth() const;
  void setFadeWidth(float w);

  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

  void onStop() override;
  void onUnload() override;

private:
  bool ensurePipeline();
  bool ensureMesh();
};
