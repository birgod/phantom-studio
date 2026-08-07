#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhLighting3d.hpp"
#include <memory>

class PH_API PhLightComponent3d : public PhComponent3d {
public:
  enum class LightType { Directional, Point, Spot };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLightComponent3d();
  ~PhLightComponent3d() override;

  PhLightComponent3d(const PhLightComponent3d &) = delete;
  PhLightComponent3d &operator=(const PhLightComponent3d &) = delete;
  PhLightComponent3d(PhLightComponent3d &&) = delete;
  PhLightComponent3d &operator=(PhLightComponent3d &&) = delete;

  void setLightType(LightType type);
  LightType getLightType() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  void setIntensity(float intensity);
  float getIntensity() const;

  void setRange(float range);
  float getRange() const;

  void setSpotAngle(float angle);
  float getSpotAngle() const;

  void setInnerSpotAngle(float angle);
  float getInnerSpotAngle() const;

  void setCastShadows(bool castShadows);
  bool getCastShadows() const;

  // Resolve this light against its node's world transform. Returns false when
  // it cannot light anything (no node, or nothing would reach a surface), so
  // the collector can drop it instead of spending one of the shader's slots.
  bool getRenderData(PhLightRenderData &out) const;

  // Editor visualization of the light shape (arrows / range circles / cone).
  void renderGizmo(const PhEditorDrawContext &context) override;

protected:
  void onUpdate(double deltaTime) override;
};
