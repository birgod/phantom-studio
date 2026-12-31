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
  // What the intensity counts. A Relative one is as bright in every camera. The
  // others go through the camera's exposure (PhCameraComponent3d), and light
  // one that has none as if a candela per square metre were white.
  //
  // Lux is what falls on a surface facing it, of a Directional light the only
  // way it is measured whatever is set here; of the others a metre off, where
  // it is as many as candela, along the middle of what they light.
  enum class LightUnit { Relative, Lumen, Candela, Lux };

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

  void setUnit(LightUnit unit);
  LightUnit unit() const;

  // The colour of what glows at so many kelvin, times the colour above. The sun
  // has 5800, a candle 1900.
  void setUseColorTemperature(bool use);
  bool useColorTemperature() const;
  void setColorTemperature(float kelvin);
  float colorTemperature() const;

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

  // How many pixels its shadow map is across, or each of the six that a light
  // to all sides has. Rounded to a multiple of 512, and less where there is no
  // room for it (PhShadowAtlas).
  void setShadowResolution(int pixels);
  int shadowResolution() const;

  // Of a Directional light, how many maps what a camera sees up to
  // shadowDistance is parted into, the near ones finer. They are drawn for each
  // view. With 1 there is one map of all of the scene, for all views.
  void setShadowCascades(int count);
  int shadowCascades() const;
  void setShadowDistance(float metres);
  float shadowDistance() const;

  // How large what shines is: the radius of a Point's or Spot's bulb, and how
  // many degrees across a Directional light looks, the sun 0.53. With 0 its
  // shadows have hard edges, else softer ones the further off what throws them
  // is.
  void setSourceRadius(float metres);
  float sourceRadius() const;
  void setAngularDiameter(float degrees);
  float angularDiameter() const;

  // Of a Directional light, for how many metres towards it what the camera sees
  // is looked through for what is in its way: for things too small, or too near
  // what they stand on, for its shadow map. 0 for not at all. The first light
  // that has it, has it.
  void setContactShadowDistance(float metres);
  float contactShadowDistance() const;

  bool getLightData(PhLightRenderData &out) const override;
  PhGpuTexture *cookieTexture() const override;
  bool wantsDepthMap() const override;
  uint32_t depthMapCount() const override;
  int depthMapSize() const override;
  int depthMapCascades(float &distance) const override;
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
