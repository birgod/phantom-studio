#include "render/PhPointGrid.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "render/PhGpuSort.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <mutex>
#include <span>
#include <utility>

namespace {

constexpr uint32_t kThreads = 64;
constexpr uint32_t kPointBytes = 32;
constexpr uint32_t kPlaceBytes = 8;
constexpr uint32_t kFewestPlaces = 1024;

struct Uniform {
  uint32_t counts[4]{};
  uint32_t ring[4]{};
  float size[4]{};
};
static_assert(sizeof(Uniform) == 48);

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  // [of particles][gathering]
  std::array<std::array<std::unique_ptr<PhGpuComputePipeline>, 2>, 2> stages;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuComputePipeline *pipelineOf(PhGpuServer &server, bool particles,
                                 bool gathering) {
  static constexpr const char *kPaths[2][2] = {
      {"exe://shader/point_grid.comp.spv",
       "exe://shader/point_grid_gather.comp.spv"},
      {"exe://shader/point_grid_particles.comp.spv",
       "exe://shader/point_grid_particles_gather.comp.spv"}};
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.stages[particles][gathering];
  if (slot)
    return slot.get();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      PipelineCache &dropped = pipelineCache();
      std::lock_guard held(dropped.mutex);
      dropped.stages = {};
      dropped.teardownServer = nullptr;
    });
  }
  PhGpuComputePipeline::Desc desc;
  desc.path = kPaths[particles][gathering];
  desc.readOnlyStorageBuffers = gathering ? 2 : 1;
  desc.readWriteStorageBuffers = 2;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  auto made = server.device()->newComputePipeline();
  if (!made->create(desc))
    return nullptr;
  slot = std::move(made);
  return slot.get();
}

bool ensure(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
            uint32_t bytes) {
  if (buffer && buffer->size() >= bytes)
    return true;
  auto made = device.newBuffer();
  made->setType(PhGpuBufferType::Storage);
  made->setSize(bytes);
  if (!made->create())
    return false;
  buffer = std::move(made);
  return true;
}

} // namespace

struct PhPointGrid::Impl {
  std::unique_ptr<PhGpuBuffer> pairs; // PhGpuSort's: a place, then a number
  std::unique_ptr<PhGpuBuffer> points;
  std::unique_ptr<PhGpuBuffer> places;
  uint32_t mask = 0;
};

PhPointGrid::PhPointGrid() : _impl(std::make_unique<Impl>()) {}
PhPointGrid::~PhPointGrid() = default;

bool PhPointGrid::build(PhGpuCommandBuffer &commands, const Source &source,
                        float reach, uint32_t room) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device() || !source.buffer ||
      source.count > PhGpuPoints::MostPoints || !(reach > 0.0f))
    return false;
  PhGpuComputePipeline *place = pipelineOf(*server, source.particles, false);
  PhGpuComputePipeline *gather = pipelineOf(*server, source.particles, true);
  room = std::max({room, source.count, 1u});
  // As many places as points, so that few cubes share one.
  const uint32_t places =
      std::bit_ceil(std::max(std::max(source.count, 1u), kFewestPlaces));
  PhGpuDevice &device = *server->device();
  if (!place || !gather ||
      !ensure(device, _impl->pairs, room * PhGpuSort::PairSize) ||
      !ensure(device, _impl->points, room * kPointBytes) ||
      !ensure(device, _impl->places,
              std::bit_ceil(std::max(room, kFewestPlaces)) * kPlaceBytes))
    return false;
  _impl->mask = places - 1;

  Uniform uniform;
  uniform.counts[0] = source.count;
  uniform.counts[1] = _impl->mask;
  uniform.counts[2] = source.layout == PhPointLayout::Full ? 1 : 0;
  uniform.ring[0] = source.first;
  uniform.ring[1] = std::max(source.slots, 1u);
  uniform.size[0] = reach;
  const PhByteArray params(reinterpret_cast<const uint8_t *>(&uniform),
                           sizeof(uniform));
  // All in place, though the last build may still be read: that comes before
  // in the queue.
  const auto run = [&](PhGpuComputePipeline &pipeline, PhGpuBuffer &written,
                       std::span<PhGpuBuffer *const> read, uint32_t threads) {
    PhGpuBuffer *const both[] = {&written, _impl->places.get()};
    if (!commands.beginComputePass(both, true))
      return false;
    commands.bindComputePipeline(pipeline);
    commands.bindComputeStorageBuffers(0, read);
    commands.pushComputeUniformData(0, params);
    commands.dispatch((threads + kThreads - 1) / kThreads);
    commands.endComputePass();
    return true;
  };
  PhGpuBuffer *const read[] = {source.buffer, _impl->pairs.get()};
  // The places are cleared even without a point.
  if (!run(*place, *_impl->pairs, std::span(read).first(1),
           std::max(places, source.count)))
    return false;
  return source.count == 0 ||
         (PhGpuSort::sort(commands, *_impl->pairs, source.count) &&
          run(*gather, *_impl->points, read, source.count));
}

PhGpuBuffer *PhPointGrid::points() const { return _impl->points.get(); }
PhGpuBuffer *PhPointGrid::places() const { return _impl->places.get(); }
uint32_t PhPointGrid::placeMask() const { return _impl->mask; }

void PhPointGrid::release() {
  _impl->pairs.reset();
  _impl->points.reset();
  _impl->places.reset();
  _impl->mask = 0;
}
