#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSettings.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhNode3d;
class PhPointLinks;

// Lines between the points of a cloud that are near one another
// (PhPointLinks): of what its node shows, or another does.
class PH_API PhPointLinksComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointLinksComponent3d();
  ~PhPointLinksComponent3d() override;

  PhPointLinksComponent3d(const PhPointLinksComponent3d &) = delete;
  PhPointLinksComponent3d &operator=(const PhPointLinksComponent3d &) = delete;

  // Whose points; without one its own node's.
  PhRef<PhNode3d> source() const;
  void setSource(PhRef<PhNode3d> source);

  // Metres in the world, as the width.
  float distance() const;
  void setDistance(float metres);
  // PhPointLinks::Finding's.
  int most() const;
  void setMost(int most);
  bool sourceColor() const;
  void setSourceColor(bool take);

  float width() const;
  void setWidth(float metres);
  // Times the points' own, if they take that.
  const PhColor &color() const;
  void setColor(const PhColor &color);
  float brightness() const;
  void setBrightness(float brightness);
  PhParticleBlend blend() const;
  void setBlend(PhParticleBlend blend);

  PhDiagnostic status() const;
  const PhPointLinks &links() const;

  bool drawsInPass(PhRender3dPass pass) const override;
  void lateUpdateContent() override;
  void render3d(const PhRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  // Of a view's masks alone: they stop no light.
  void renderDepth3d(const PhDepthRender3dContext &context) override;

protected:
  void onStop() override;
};
