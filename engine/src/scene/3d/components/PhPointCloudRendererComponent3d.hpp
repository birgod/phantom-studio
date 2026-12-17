#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhPointCloudDraw3d.hpp"

#include <memory>

class PhPointCloudResource;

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

  void setPointCloud(PhRef<PhPointCloudResource> pointCloud);
  PhRef<PhPointCloudResource> pointCloud() const;

  void setColorMode(PhPointCloudColorMode mode);
  PhPointCloudColorMode colorMode() const;

  void setConstantColor(const PhColor &color);
  PhColor constantColor() const;

  // In pixels or metres, as the size unit says.
  void setPointSize(float pointSize);
  float pointSize() const;
  void setSizeUnit(PhPointSizeUnit unit);
  PhPointSizeUnit sizeUnit() const;
  void setPointShape(PhPointShape shape);
  PhPointShape pointShape() const;
  // Eye-dome lighting over the picture while this is in view: shading from
  // depth that shows the cloud's shape. 0 is off.
  void setEyeDome(float strength);
  float eyeDome() const;
  void setEyeDomeRadius(float pixels);
  float eyeDomeRadius() const;

  void setIntensityRange(float minIntensity, float maxIntensity);
  float minIntensity() const;
  float maxIntensity() const;

  void setPickRadius(float radius);
  float pickRadius() const;

  void render3d(const PhRender3dContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onStop() override;
};
