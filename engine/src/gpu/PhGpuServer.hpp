#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include "PhObject.hpp"
#include "PhSubsystem.hpp"
#include <memory>

class PhGpuDevice;

class PH_API PhGpuServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuServer();
  ~PhGpuServer() override;

  PhGpuServer(const PhGpuServer &) = delete;
  PhGpuServer &operator=(const PhGpuServer &) = delete;
  PhGpuServer(PhGpuServer &&) = delete;
  PhGpuServer &operator=(PhGpuServer &&) = delete;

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
