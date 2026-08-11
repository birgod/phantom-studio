#pragma once

#include "PhApi.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>

class PhGraphScene;
class PhGraphNode;

struct PhGraphFrameContext {
  double deltaTime = 0.0;
  double sceneTime = 0.0;
  uint64_t frameIndex = 0;
};

struct PhGraphExecutionLimits {
  size_t maxExecEventsPerTick = 1024;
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
  void processNode(PhGraphScene &scene, PhGraphNode *node);
  void update(PhGraphScene &scene, const PhGraphFrameContext &context);

  // Recompile and publish the signal chain if the topology changed. Called by
  // update(); public so a test can drive it without a frame.
  void syncSignalChain(PhGraphScene &scene);
  PhGraphExecutionLimits executionLimits() const;
  void setExecutionLimits(const PhGraphExecutionLimits &limits);
  void reset();
};
