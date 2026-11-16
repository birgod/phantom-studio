#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhLightSource3d.hpp"

#include <memory>

class PH_API PhLightComponent3d : public PhLightSource3d {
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

  bool getLightData(PhLightRenderData &out) const override;
  bool wantsDepthMap() const override;
  uint32_t depthMapCount() const override;
  bool getDepthMapMatrix(const PhAABB &sceneBounds, uint32_t index,
                         PhMatrix4f &out) const override;

  // Editor visualization. The marker is always drawn; what the light covers
  // (range, cone, direction) appears only while it is selected.
  void renderGizmo(const PhEditorDrawContext &context) override;

  // Selectable by clicking its marker, which is measured in screen pixels
  // because that is how it is drawn.
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};
