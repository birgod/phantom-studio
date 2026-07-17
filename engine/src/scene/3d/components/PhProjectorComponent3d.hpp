#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <memory>

class PhTextureResource;
class PhGpuTexture;

class PH_API PhProjectorComponent3d : public PhComponent3d {
public:
  enum class ProjectionType { Perspective, Orthographic };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhProjectorComponent3d();
  ~PhProjectorComponent3d() override;

  PhProjectorComponent3d(const PhProjectorComponent3d &) = delete;
  PhProjectorComponent3d &operator=(const PhProjectorComponent3d &) = delete;
  PhProjectorComponent3d(PhProjectorComponent3d &&) = delete;
  PhProjectorComponent3d &operator=(PhProjectorComponent3d &&) = delete;

  void setPerspective(float fieldOfView, float nearPlane, float farPlane);
  void setOrthographic(float left, float right, float bottom, float top,
                       float nearPlane, float farPlane);

  void setProjectionType(ProjectionType type);
  ProjectionType getProjectionType() const;

  PhMatrix4f getProjectionMatrix() const;
  PhMatrix4f getViewMatrix() const;
  PhMatrix4f getViewProjectionMatrix() const;

  void setFieldOfView(float fieldOfView);
  float getFieldOfView() const;

  // Native output resolution. The aspect ratio of the projection is derived
  // from it.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const;

  float getAspectRatio() const;

  void setNearPlane(float nearPlane);
  float getNearPlane() const;

  void setFarPlane(float farPlane);
  float getFarPlane() const;

  void setLensShift(const PhVector2f &shift);
  PhVector2f getLensShift() const;

  void setTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getTexture() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  void setIntensity(float intensity);
  float getIntensity() const;

  void setOpacity(float opacity);
  float getOpacity() const;

  void setAngleFadeStart(float angleFadeStart);
  float getAngleFadeStart() const;

  void setAngleFadeEnd(float angleFadeEnd);
  float getAngleFadeEnd() const;

  void setOcclusionBias(float bias);
  float getOcclusionBias() const;

  void setOcclusionMapSize(int size);
  int getOcclusionMapSize() const;

  bool prepareOcclusionResources();
  PhGpuTexture *getOcclusionColorTarget() const;
  PhGpuTexture *getOcclusionDepthTarget() const;

  // Occlusion map reuse. The signature covers every input the map is rendered
  // from, so a match means re-rendering would reproduce the same depth exactly.
  bool occlusionMapMatches(uint64_t signature) const;
  void markOcclusionMapRendered(uint64_t signature);

  bool getRenderData(PhProjectorRenderData &out);

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onUpdate(double deltaTime) override;
};
