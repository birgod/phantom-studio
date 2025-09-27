#pragma once

#include "PhApi.hpp"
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

  // Delete copy/move to avoid DLL boundary issues
  PhGraphicsServer(const PhGraphicsServer &) = delete;
  PhGraphicsServer &operator=(const PhGraphicsServer &) = delete;
  PhGraphicsServer(PhGraphicsServer &&) = delete;
  PhGraphicsServer &operator=(PhGraphicsServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void render();

  // Graphics settings
  void setResolution(int width, int height);
  void setVSync(bool enabled);
  bool isInitialized() const;
};
