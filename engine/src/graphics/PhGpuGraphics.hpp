#pragma once

#include "PhApi.hpp"
#include "PhGpuCommand.hpp"
#include "PhGpuContext.hpp"
#include "PhObject.hpp"
#include <functional>
#include <future>
#include <memory>
#include <vector>

class PH_API PhGpuGraphics : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuGraphics();
  ~PhGpuGraphics() override;

  PhGpuGraphics(const PhGpuGraphics &) = delete;
  PhGpuGraphics &operator=(const PhGpuGraphics &) = delete;
  PhGpuGraphics(PhGpuGraphics &&) = delete;
  PhGpuGraphics &operator=(PhGpuGraphics &&) = delete;

  // Immediate execution (returns future)
  std::future<bool> initialize(int width, int height);
  std::future<void> shutdown();

  // Deferred execution (batched)
  void submitFrame();
  void submitCustomCommand(std::function<void()> func);

  // Flush accumulated deferred commands
  void flush();
  std::future<void> flushAsync();

  bool isInitialized() const;

  // Access to context
  PhGpuContext *getContext();
  const PhGpuContext *getContext() const;

private:
  void gpuThreadLoop();
  void enqueueCommand(PhGpuCommand &&command);

  std::vector<PhGpuCommand> _pendingCommands;
};
