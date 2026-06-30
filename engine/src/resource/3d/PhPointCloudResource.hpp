#pragma once

#include "PhApi.hpp"
#include "PhPointCloud.hpp"
#include "PhResource.hpp"
#include <memory>

class PhGpuBuffer;

class PH_API PhPointCloudResource : public PhResource {
public:
  struct GpuPoint {
    PhVector3f position;
    PhColor color = PhColor::White;
    float intensity = 0.0f;
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointCloudResource();
  ~PhPointCloudResource() override;

  PhPointCloudResource(const PhPointCloudResource &) = delete;
  PhPointCloudResource &operator=(const PhPointCloudResource &) = delete;
  PhPointCloudResource(PhPointCloudResource &&) = delete;
  PhPointCloudResource &operator=(PhPointCloudResource &&) = delete;

  void setPointCloud(PhPointCloud pointCloud);
  const PhPointCloud &getPointCloud() const;

  uint32_t getPointCount() const;
  const PhAABB &getLocalBounds() const;

  void setDynamic(bool dynamic);
  bool isDynamic() const;

  void prepareGpuResources();
  PhGpuBuffer *getPointBuffer() const;
  bool isGpuReady() const;

protected:
  void onEnable() override;
  void onDisable() override;
  void onUnload() override;
};
