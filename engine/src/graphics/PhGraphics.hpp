#pragma once

#include "PhApi.hpp"
#include "PhGpuCommand.hpp"
#include "PhObject.hpp"
#include <functional>
#include <future>
#include <memory>
#include <vector>

class PH_API PhGraphics : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphics();
  ~PhGraphics() override;

  PhGraphics(const PhGraphics &) = delete;
  PhGraphics &operator=(const PhGraphics &) = delete;
  PhGraphics(PhGraphics &&) = delete;
  PhGraphics &operator=(PhGraphics &&) = delete;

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

private:
  void gpuThreadLoop();
  void enqueueCommand(PhGpuCommand &&command);

  std::vector<PhGpuCommand> _pendingCommands;
};
