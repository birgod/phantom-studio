#pragma once

#include "core/PhPointCloud.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

class PhGpuBuffer;

class PH_API PhPointCloudResource : public PhResource {
public:
  // The vertex the renderer draws: the cloud's own packed layout, so a cloud
  // already in it is uploaded as it is.
  using GpuPoint = PhPointCloud::PackedPoint;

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

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;
  bool saveSource(const std::string &path) const;

  uint32_t getPointCount() const;
  const PhAABB &getLocalBounds() const;

  void setDynamic(bool dynamic);
  bool isDynamic() const;

  void prepareGpuResources();
  PhGpuBuffer *getPointBuffer() const;
  bool isGpuReady() const;

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
  void onEnable() override;
  void onDisable() override;
  void onUnload() override;
};
