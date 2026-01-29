#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PhGpuDevice;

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

  bool isInitialized() const;

  // Get PhGpuDevice
  PhGpuDevice *getDevice();
  const PhGpuDevice *getDevice() const;
};
