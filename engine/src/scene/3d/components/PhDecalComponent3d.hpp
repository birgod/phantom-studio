#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhLightSource3d.hpp"

#include <memory>

class PhTextureResource;

/**
 * @brief A picture put on whatever surfaces are in a box
 *
 * A stain, a crack, a sign, a puddle: it makes the surface another there, and
 * the surface is then lit as it always is. The box is about the node, which
 * looks along its Z axis at the surface; X is to the right of the picture and Y
 * up. What is named as in PhPbrMaterial3dResource is what it is there.
 *
 * On PBR materials, those of a shader graph too. A Lit material takes its
 * colour, its glow and its normal map; an Unlit one nothing. ⚠️ Decals and
 * lights share the frame's PhFrameLighting::MaxLights, and their pictures the
 * PhCookieAtlas::MaxCookies.
 */
class PH_API PhDecalComponent3d : public PhLightSource3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDecalComponent3d();
  ~PhDecalComponent3d() override;

  // Of the box, in metres before the node's scale.
  PhVector3f size() const;
  void setSize(const PhVector3f &size);

  PhColor baseColor() const;
  void setBaseColor(const PhColor &color);
  // Its alpha is where the decal is, for the other maps too.
  PhRef<PhTextureResource> baseColorMap() const;
  void setBaseColorMap(PhRef<PhTextureResource> texture);
  float opacity() const;
  void setOpacity(float opacity);
  // How much of its colour it gives: at 0 the surface keeps its own, and only
  // what is below changes.
  float colorWeight() const;
  void setColorWeight(float weight);

  float baseMetalness() const;
  void setBaseMetalness(float metalness);
  float specularRoughness() const;
  void setSpecularRoughness(float roughness);
  // glTF's: green is roughness, blue is metalness.
  PhRef<PhTextureResource> metalnessRoughnessMap() const;
  void setMetalnessRoughnessMap(PhRef<PhTextureResource> texture);
  // How much of its roughness and metalness it gives. As much it lies on a coat
  // and on fuzz.
  float surfaceWeight() const;
  void setSurfaceWeight(float weight);

  PhRef<PhTextureResource> normalMap() const;
  void setNormalMap(PhRef<PhTextureResource> texture);
  float normalScale() const;
  void setNormalScale(float scale);

  // The picture shines so much, in this colour; without a picture all of it.
  PhColor emissionColor() const;
  void setEmissionColor(const PhColor &color);
  float emissionLuminance() const;
  void setEmissionLuminance(float luminance);

  // Over how much of the way from the middle of the box to its front and back
  // it fades, 0 to 1.
  float depthFade() const;
  void setDepthFade(float fade);
  // How far a surface may be turned away from it, in degrees: the sides of
  // what it is put on would show it drawn out.
  float angleLimit() const;
  void setAngleLimit(float degrees);

  bool isDecal() const override { return true; }
  // A higher one lies on a lower one.
  int sortingOrder() const override;
  void setSortingOrder(int order);

  bool getLightData(PhLightRenderData &out) const override;
  bool wantsDepthMap() const override { return false; }
  bool getDepthMapMatrix(const PhAABB & /*sceneBounds*/, uint32_t /*index*/,
                         PhMatrix4f & /*out*/) const override {
    return false;
  }
  PhGpuTexture *cookieTexture() const override;
  std::array<PhGpuTexture *, 2> detailTextures() const override;

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onUpdate(double deltaTime) override;
};
