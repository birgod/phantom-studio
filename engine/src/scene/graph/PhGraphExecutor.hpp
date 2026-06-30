#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>

class PhGraphScene;

struct PhGraphFrameContext {
  double deltaTime = 0.0;
  double sceneTime = 0.0;
  uint64_t frameIndex = 0;
};

class PH_API PhGraphExecutor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphExecutor();
  ~PhGraphExecutor();

  PhGraphExecutor(const PhGraphExecutor &) = delete;
  PhGraphExecutor &operator=(const PhGraphExecutor &) = delete;
  PhGraphExecutor(PhGraphExecutor &&) = delete;
  PhGraphExecutor &operator=(PhGraphExecutor &&) = delete;

  void processAll(PhGraphScene &scene);
  void update(PhGraphScene &scene, const PhGraphFrameContext &context);
  void reset();
};
