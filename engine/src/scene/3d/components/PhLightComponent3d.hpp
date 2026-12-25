#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhLightSource3d.hpp"

#include <memory>

class PhGpuTexture;
class PhTextureResource;

class PH_API PhLightComponent3d : public PhLightSource3d {
public:
  // The last two are flat surfaces about the node, across its X and Y axes:
  // soft light, and a highlight of their shape on what is glossy.
  enum class LightType { Directional, Point, Spot, Rectangle, Disk };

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
  LightType lightType() const;

  void setColor(const PhColor &color);
  PhColor color() const;

  void setIntensity(float intensity);
  float intensity() const;

  void setRange(float range);
  float range() const;

  void setSpotAngle(float angle);
  float spotAngle() const;

  void setInnerSpotAngle(float angle);
  float innerSpotAngle() const;

  // Of a rectangle or disk, in metres before the node's scale. A disk of two
  // sizes is an ellipse.
  void setAreaWidth(float width);
  float areaWidth() const;

  void setAreaHeight(float height);
  float areaHeight() const;

  // Whether it shines from its back too.
  void setTwoSided(bool twoSided);
  bool twoSided() const;

  // What a rectangle or disk shows and shines with, a video or another scene
  // too: seen from the front, and spread over what it lights. White without.
  void setTexture(PhRef<PhTextureResource> texture);
  PhRef<PhTextureResource> texture() const;

  void setCastShadows(bool castShadows);
  bool castShadows() const;

  bool getLightData(PhLightRenderData &out) const override;
  PhGpuTexture *cookieTexture() const override;
  bool wantsDepthMap() const override;
  uint32_t depthMapCount() const override;
  bool getDepthMapMatrix(const PhAABB &sceneBounds, uint32_t index,
                         PhMatrix4f &out) const override;

  // Editor visualization. The marker is always drawn; what the light covers
  // (range, cone, surface, direction) appears only while it is selected.
  void renderGizmo(const PhEditorDrawContext &context) override;

  // Selectable by clicking its marker, which is measured in screen pixels
  // because that is how it is drawn.
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};
