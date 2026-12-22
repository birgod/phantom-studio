#include "render/PhGpuSort.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <array>
#include <memory>
#include <mutex>
#include <utility>

namespace {

// sort.comp.hlsl's.
constexpr uint32_t kThreads = 256;
constexpr uint32_t kHeld = 512;

enum Stage : size_t { Blocks, Fold, Halve, Finish, StageCount };

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, StageCount> stages;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

bool ensure(PipelineCache &cache) {
  std::lock_guard lock(cache.mutex);
  if (cache.stages.back())
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      auto &dropped = pipelineCache();
      std::lock_guard dropping(dropped.mutex);
      for (auto &stage : dropped.stages)
        stage.reset();
      dropped.teardownServer = nullptr;
    });
  }
  constexpr std::array<const char *, StageCount> kPaths = {
      "exe://shader/sort_blocks.comp.spv", "exe://shader/sort_fold.comp.spv",
      "exe://shader/sort_halve.comp.spv", "exe://shader/sort_finish.comp.spv"};
  for (size_t i = 0; i < StageCount; ++i) {
    PhGpuComputePipeline::Desc desc;
    desc.path = kPaths[i];
    desc.readWriteStorageBuffers = 1;
    desc.uniformBuffers = 1;
    desc.threadsX = kThreads;
    auto made = server->device()->newComputePipeline();
    if (!made->create(desc))
      return false;
    cache.stages[i] = std::move(made);
  }
  return true;
}

} // namespace

bool PhGpuSort::sort(PhGpuCommandBuffer &commands, PhGpuBuffer &pairs,
                     uint32_t count) {
  if (count < 2)
    return true;
  PipelineCache &cache = pipelineCache();
  if (!ensure(cache))
    return false;
  PhGpuBuffer *const written[] = {&pairs};
  // A pass each: a stage goes on from the last one's result.
  const auto run = [&](Stage stage, uint32_t block) {
    if (!commands.beginComputePass(written, true))
      return false;
    commands.bindComputePipeline(*cache.stages[stage]);
    const uint32_t params[4] = {count, block, 0, 0};
    commands.pushComputeUniformData(
        0,
        PhByteArray(reinterpret_cast<const uint8_t *>(params), sizeof(params)));
    // Two pairs to a thread, and every block begun gone through: a fold
    // starts from its far end.
    const uint32_t threads = (count + block - 1) / block * (block / 2);
    commands.dispatch((threads + kThreads - 1) / kThreads);
    commands.endComputePass();
    return true;
  };
  if (!run(Blocks, kHeld))
    return false;
  for (uint32_t sorted = kHeld * 2; sorted / 2 < count; sorted *= 2) {
    if (!run(Fold, sorted))
      return false;
    for (uint32_t block = sorted / 2; block > kHeld; block /= 2)
      if (!run(Halve, block))
        return false;
    if (!run(Finish, kHeld))
      return false;
  }
  return true;
}
