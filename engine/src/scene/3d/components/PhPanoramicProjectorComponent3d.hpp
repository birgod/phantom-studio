#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhEnvironmentMap.hpp"
#include "PhLightSource3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhTextureResource;

// A projector that throws in every direction rather than through a frustum: a
// fisheye onto a dome, a full surround rig.
//
// Not a PhProjectorComponent3d. An ordinary projector is a rectangle with a
// field of view and a lens shift, and those describe nothing here -- what this
// throws is shaped by the layout its image is written in. It is the same split
// as PhPanoramicCameraComponent3d against a camera, and for the same reason:
// there is no frustum to speak of.
//
// The image is read by direction through the mapping an environment is read
// with, so a panorama rendered by PhPanoramicCameraComponent3d can be projected
// straight back out.
class PH_API PhPanoramicProjectorComponent3d : public PhLightSource3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPanoramicProjectorComponent3d();
  ~PhPanoramicProjectorComponent3d() override;

  PhPanoramicProjectorComponent3d(const PhPanoramicProjectorComponent3d &) =
      delete;
  PhPanoramicProjectorComponent3d &
  operator=(const PhPanoramicProjectorComponent3d &) = delete;

  // How the image reaches the surfaces it covers -- the same choice an
  // ordinary projector offers, and for the same reason. `Light` emits, so it
  // adds and falls off; `Decal` pastes the image on regardless of the lighting.
  enum class ShadingMode { Light, Decal };

  void setShadingMode(ShadingMode mode);
  ShadingMode getShadingMode() const;

  // How a Decal combines with what is already on the surface.
  enum class BlendMode { Normal, Additive, Multiply };

  void setBlendMode(BlendMode mode);
  BlendMode getBlendMode() const;

  void setOpacity(float opacity);
  float getOpacity() const;

  void setOcclusionBias(float bias);
  float getOcclusionBias() const;

  // Which layout the image is written in. Domemaster throws the upper
  // hemisphere and nothing below its horizon; the other two cover everything.
  void setLayout(PhEnvironmentLayout layout);
  PhEnvironmentLayout getLayout() const;

  void setTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getTexture() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  void setIntensity(float intensity);
  float getIntensity() const;

  // How far it carries. It has no frustum, so this is the whole of its reach:
  // the light falls off as 1/d^2 and is windowed to nothing here, and the
  // occlusion maps are drawn to it.
  void setRange(float range);
  float getRange() const;

  // Lights only in Light mode; in Decal mode it draws in the decal pass and
  // contributes nothing to the lighting.
  bool getLightData(PhLightRenderData &out) const override;

  // The decal pass's view of it. False in Light mode. `viewProjection` is
  // world -> its own frame rather than a projection: there is no frustum.
  bool getRenderData(PhProjectorRenderData &out) const;

  // Always, and in every direction: light must not pass through a wall, and
  // this one shines everywhere, so what it can see is the six views a point
  // light needs.
  bool wantsDepthMap() const override { return true; }
  uint32_t depthMapCount() const override;
  bool getDepthMapMatrix(const PhAABB &sceneBounds, uint32_t index,
                         PhMatrix4f &out) const override;
  PhGpuTexture *getCookieTexture() const override;

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onLoad() override;
  void onUnload() override;
};
