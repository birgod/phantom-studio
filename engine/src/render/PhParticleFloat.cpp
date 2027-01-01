#include "render/PhParticleFloat.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhWaterRipples.hpp"
#include "render/PhWaterStages.hpp"
#include "render/PhWaterWaves.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>

#include <Eigen/Dense>

namespace {

constexpr uint32_t kThreads = 64;

struct Uniform {
  float toWater[16]{};
  float fromWater[16]{};
  uint32_t range[4]{};
  uint32_t liquid[4]{};
  float fall[4]{};
  float sizes[4]{};
  float tiles[4]{};
};
static_assert(sizeof(Uniform) == 208);

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuComputePipeline> onLiquid;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuComputePipeline *onLiquid() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  PipelineCache &cache = pipelineCache();
  const std::lock_guard lock(cache.mutex);
  if (cache.onLiquid)
    return cache.onLiquid.get();
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      auto &dropped = pipelineCache();
      const std::lock_guard dropping(dropped.mutex);
      dropped.onLiquid.reset();
      dropped.teardownServer = nullptr;
    });
  }
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://shader/particle_float.comp.spv";
  desc.readOnlyStorageBuffers = 3;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  auto made = server->device()->newComputePipeline();
  if (!made->create(desc))
    return nullptr;
  cache.onLiquid = std::move(made);
  return cache.onLiquid.get();
}

Uniform uniformOf(const PhParticleFloat::Floating &floating) {
  Uniform u;
  const PhMatrix4f back = floating.toWater.inverse();
  std::memcpy(u.toWater, floating.toWater.data(), sizeof(u.toWater));
  std::memcpy(u.fromWater, back.data(), sizeof(u.fromWater));
  u.range[0] = floating.first;
  u.range[1] = std::max(floating.slots, 1u);
  u.range[2] = floating.count;
  u.fall[0] = floating.gravity.x();
  u.fall[1] = floating.gravity.y();
  u.fall[2] = floating.gravity.z();
  u.fall[3] = floating.step;
  return u;
}

} // namespace

bool PhParticleFloat::on(PhGpuCommandBuffer &commands, const Floating &floating,
                         const Liquid &liquid) {
  if (floating.count == 0)
    return true;
  Uniform u = uniformOf(floating);
  u.liquid[0] = liquid.first;
  u.liquid[1] = std::max(liquid.slots, 1u);
  u.liquid[2] = liquid.placeMask;
  u.sizes[0] = liquid.reach;
  // As fast as what falls by its weight over one of them, and by nothing a
  // reach in a fifth of a second.
  const float weight = (floating.toWater.toEigen().topLeftCorner<3, 3>() *
                        floating.gravity.toEigen())
                           .norm();
  u.sizes[1] = weight > 0.0f ? std::sqrt(0.5f * weight * liquid.reach)
                             : 5.0f * liquid.reach;
  PhGpuComputePipeline *const pipeline = onLiquid();
  PhGpuBuffer *const written[] = {floating.particles};
  if (!pipeline || !commands.beginComputePass(written, true))
    return false;
  PhGpuBuffer *const read[] = {liquid.gridPoints, liquid.gridPlaces,
                               liquid.particles};
  commands.bindComputePipeline(*pipeline);
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&u), sizeof(u)));
  commands.dispatch((floating.count + kThreads - 1) / kThreads);
  commands.endComputePass();
  return true;
}

bool PhParticleFloat::on(PhGpuCommandBuffer &commands, const Floating &floating,
                         const Surface &surface) {
  if (floating.count == 0)
    return true;
  const PhWaterStages *stages = PhWaterStages::get();
  if (!stages)
    return false;
  const bool hasWaves = surface.waves->isAny() && surface.waves->shape(0);
  PhGpuTexture *const ripples = surface.ripples->shown();
  Uniform u = uniformOf(floating);
  u.sizes[0] = surface.size.x();
  u.sizes[1] = surface.size.y();
  u.sizes[2] = hasWaves ? 1.0f : 0.0f;
  u.sizes[3] = ripples ? 1.0f : 0.0f;
  std::ranges::copy(surface.waves->sides(), u.tiles);
  PhGpuBuffer *const written[] = {floating.particles};
  if (!commands.beginComputePass(written, true))
    return false;
  commands.bindComputePipeline((*stages)[PhWaterStages::Float]);
  commands.bindComputeSampler(0, ripples ? *ripples : stages->none(),
                              stages->ending());
  for (uint32_t i = 0; i < PhWaterWaves::Tiles; ++i)
    commands.bindComputeSampler(
        1 + i, hasWaves ? *surface.waves->shape(i) : stages->none(),
        stages->repeating());
  commands.pushComputeUniformData(0, PhWaterStages::bytesOf(u));
  commands.dispatch(PhWaterStages::groups(floating.count, PhWaterStages::Line));
  commands.endComputePass();
  return true;
}
