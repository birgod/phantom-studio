#pragma once

#include "PhApi.hpp"
#include <memory>
#include <string>

class PH_API PhGpuDevice {
public:
  PhGpuDevice();
  ~PhGpuDevice();

  // Lifecycle
  bool initialize(bool enableValidation = false);
  void finalize();
  bool isInitialized() const;

  // Device info
  std::string getDeviceName() const;
  std::string getDriverName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
