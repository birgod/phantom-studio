#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhEdgeBlend.hpp"
#include "PhMaterialProvider2d.hpp"
#include <memory>

class PhMaterial2d;

/**
 * @brief Soft-edge blending for a node whose picture overlaps another's
 *
 * Two projectors aimed at the same wall are set up to overlap, and the overlap
 * has to come to the same brightness as the rest. Each side ramps down across
 * the shared band with a curve shaped so the pair sums to one.
 *
 * That is a fact about where the machines are pointed, not about the content,
 * so it sits beside the node's other placement -- which is why one shared
 * canvas can feed several differently blended surfaces.
 *
 * ⚠️ The sum only holds if the overlapping nodes are drawn additively
 * (PhRendererComponent2d::BlendMode::Additive). Left on Normal, the top layer
 * covers the one under it and the overlap reads as a dark band instead.
 */
class PH_API PhEdgeBlendComponent2d : public PhComponent2d,
                                      public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEdgeBlendComponent2d();
  ~PhEdgeBlendComponent2d() override;

  PhEdgeBlendComponent2d(const PhEdgeBlendComponent2d &) = delete;
  PhEdgeBlendComponent2d &operator=(const PhEdgeBlendComponent2d &) = delete;

  const PhEdgeBlend &getBlend() const;
  void setBlend(const PhEdgeBlend &blend);

  // PhMaterialProvider2d.
  PhMaterial2d *material() const override;
};
