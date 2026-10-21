#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhGpuPipeline;
class PhGpuShader;
class PhPointCloudResource;

enum class PhPointCloudColorMode : uint8_t {
  Attribute = 0,
  Constant,
  Intensity,
  Height,
};

class PH_API PhPointCloudRendererComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointCloudRendererComponent3d();
  ~PhPointCloudRendererComponent3d() override;

  PhPointCloudRendererComponent3d(const PhPointCloudRendererComponent3d &) =
      delete;
  PhPointCloudRendererComponent3d &
  operator=(const PhPointCloudRendererComponent3d &) = delete;
  PhPointCloudRendererComponent3d(PhPointCloudRendererComponent3d &&) = delete;
  PhPointCloudRendererComponent3d &
  operator=(PhPointCloudRendererComponent3d &&) = delete;

  void setPointCloud(PhSharedRef<PhPointCloudResource> pointCloud);
  PhSharedRef<PhPointCloudResource> getPointCloud() const;

  void setColorMode(PhPointCloudColorMode mode);
  PhPointCloudColorMode getColorMode() const;

  void setConstantColor(const PhColor &color);
  PhColor getConstantColor() const;

  void setPointSize(float pointSize);
  float getPointSize() const;

  void setIntensityRange(float minIntensity, float maxIntensity);
  float getMinIntensity() const;
  float getMaxIntensity() const;

  void setPickRadius(float radius);
  float getPickRadius() const;

  void render3d(const PhRender3dContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStop() override;

private:
  // The pipeline for a pass of this many samples; null when it cannot be made.
  PhGpuPipeline *ensurePipeline(PhGpuSampleCount sampleCount);
};
