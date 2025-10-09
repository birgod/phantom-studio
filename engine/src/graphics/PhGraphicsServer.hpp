#pragma once

#include "PhApi.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGpuHandle.hpp"
#include "PhGpuTexture.hpp"
#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhGraphicsServer : public PhServerInterface, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphicsServer();
  ~PhGraphicsServer() override;

  PhGraphicsServer(const PhGraphicsServer &) = delete;
  PhGraphicsServer &operator=(const PhGraphicsServer &) = delete;
  PhGraphicsServer(PhGraphicsServer &&) = delete;
  PhGraphicsServer &operator=(PhGraphicsServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  PhGpuGraphics *getGraphics();
  const PhGpuGraphics *getGraphics() const;

  PhGpuHandle
  createTexture2d(int width, int height, PhGpuTexture::Format format,
                  const void *data = nullptr, size_t dataSize = 0,
                  PhGpuTexture::Usage usage = PhGpuTexture::Usage::Sampled);

  PhGpuHandle
  createFrameBuffer(PhGpuHandle colorTexture,
                    PhGpuHandle depthTexture = PhGpuHandle::Invalid());
  void destroyFrameBuffer(PhGpuHandle handle);

  void destroyTexture(PhGpuHandle handle);

  PhGpuResourceState getResourceState(PhGpuHandle handle) const;
  bool isResourceReady(PhGpuHandle handle) const;

  std::shared_future<void> waitForResource(PhGpuHandle handle);

  bool isInitialized() const;
};
