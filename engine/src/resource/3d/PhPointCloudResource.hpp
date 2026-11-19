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

  // Replaced whole: one already taken (getPointCloud, takeDraw) stays as it
  // was. From any thread.
  void setPointCloud(PhPointCloud pointCloud);
  std::shared_ptr<const PhPointCloud> getPointCloud() const;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;
  bool saveSource(const std::string &path) const;

  uint32_t getPointCount() const;
  PhAABB getLocalBounds() const;

  void setDynamic(bool dynamic);
  bool isDynamic() const;

  // What a draw takes, all of one cloud: the buffer (held, so a replacement
  // meanwhile cannot take it away), how many points it has and where they
  // are. Empty (count 0) when there is nothing to draw.
  struct Draw {
    std::shared_ptr<PhGpuBuffer> buffer;
    uint32_t count = 0;
    PhAABB bounds;
  };
  Draw takeDraw() const;

  void prepareGpuResources();
  // ⚠️ A draw takes a Draw instead: this can belong to a cloud replaced
  // before the draw is over.
  PhGpuBuffer *getPointBuffer() const;
  bool isGpuReady() const;
  // A file is read and packed on a loading thread.
  bool loadsInBackground() const override;
  // A cloud read from its file is let go while nothing draws it, and read
  // again when something does; a live or handed-over one is not.
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
  void onEnable() override;
  void onDisable() override;
  void onUnload() override;
};
