#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include "PhObject.hpp"
#include "PhSubsystem.hpp"
#include <memory>

class PhGpuDevice;

class PH_API PhGraphicsServer : public PhSubsystem, public PhObject {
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

  bool isInitialized() const;

  // Get PhGpuDevice
  PhGpuDevice *getDevice();
  const PhGpuDevice *getDevice() const;

  // MSAA sample count shared by all scene render passes
  // (highest device-supported count up to 4x, clamped at initialization)
  PhGpuSampleCount getMsaaSampleCount() const;
};
