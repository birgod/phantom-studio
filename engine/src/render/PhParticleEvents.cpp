#include "render/PhParticleEvents.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr uint32_t kThreads = 64;
// What is before the levels.
constexpr uint32_t kHeadBytes = 16;

struct Uniform {
  float fromOthers[16]{};
  float emitter[16]{};
  uint32_t range[4]{};
  uint32_t own[4]{};
  float birth[4]{};
  float launch[4]{};
  float body[4]{};
  float colorA[4]{};
  float colorB[4]{};
  uint32_t trail[4]{};
  uint32_t levels[12]{};
};
static_assert(sizeof(Uniform) == 304);

enum class Pass { Clear, Count, Add, Tally, Bear };
struct PassKind {
  const char *name;
  uint32_t read, written;
};
constexpr std::array<PassKind, 5> kPasses = {{{"_clear", 0, 2},
                                              {"_count", 2, 1},
                                              {"", 0, 1},
                                              {"_tally", 0, 1},
                                              {"_bear", 3, 3}}};

// For the whole process; dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, kPasses.size()> passes;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuComputePipeline *pipelineOf(PhGpuServer &server, Pass pass) {
  PipelineCache &cache = pipelineCache();
  const std::lock_guard lock(cache.mutex);
  const auto which = static_cast<size_t>(pass);
  if (cache.passes[which])
    return cache.passes[which].get();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      auto &dropped = pipelineCache();
      const std::lock_guard dropping(dropped.mutex);
      for (auto &each : dropped.passes)
        each.reset();
      dropped.teardownServer = nullptr;
    });
  }
  PhGpuComputePipeline::Desc desc;
  desc.path = std::string("exe://shader/particle_events") +
              kPasses[which].name + ".comp.spv";
  desc.readOnlyStorageBuffers = kPasses[which].read;
  desc.readWriteStorageBuffers = kPasses[which].written;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  auto made = server.device()->newComputePipeline();
  if (!made->create(desc))
    return nullptr;
  cache.passes[which] = std::move(made);
  return cache.passes[which].get();
}

bool run(PhGpuCommandBuffer &commands, Pass pass, const Uniform &uniform,
         std::span<PhGpuBuffer *const> read,
         std::span<PhGpuBuffer *const> written, uint32_t threads) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuComputePipeline *const pipeline =
      server && server->device() ? pipelineOf(*server, pass) : nullptr;
  // In place, though the last frame may still read it: that comes before in the
  // queue.
  if (!pipeline || !commands.beginComputePass(written, true))
    return false;
  commands.bindComputePipeline(*pipeline);
  if (!read.empty())
    commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                     sizeof(uniform)));
  commands.dispatch((threads + kThreads - 1) / kThreads);
  commands.endComputePass();
  return true;
}

uint32_t wholeEight(uint32_t count) { return (count + 7) & ~7u; }

// Of so many others, how many are written down at each level, up to one for
// all.
std::vector<uint32_t> levelsOf(uint32_t count) {
  std::vector<uint32_t> entries{wholeEight(count)};
  do {
    count = (count + 7) / 8;
    entries.push_back(wholeEight(count));
  } while (count > 1);
  return entries;
}

} // namespace

struct PhParticleEvents::Impl {
  // How many were born before the last step and how many in it, then how many
  // come of each of the others, of each eight and so on.
  std::unique_ptr<PhGpuBuffer> born;

  bool ensure(uint32_t bytes) {
    if (born && born->size() >= bytes)
      return true;
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!server || !server->device())
      return false;
    auto made = server->device()->newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(bytes);
    if (!made->create())
      return false;
    born = std::move(made);
    return true;
  }
};

PhParticleEvents::PhParticleEvents() : _impl(std::make_unique<Impl>()) {}
PhParticleEvents::~PhParticleEvents() = default;

bool PhParticleEvents::clear(PhGpuCommandBuffer &commands, uint32_t others,
                             const New &born) {
  uint32_t bytes = kHeadBytes;
  for (const uint32_t entries : levelsOf(others))
    bytes += entries * 4;
  if (!_impl->ensure(bytes))
    return false;
  Uniform uniform;
  uniform.own[0] = born.slots;
  PhGpuBuffer *const written[] = {_impl->born.get(), born.particles};
  return run(commands, Pass::Clear, uniform, {}, written, born.slots);
}

bool PhParticleEvents::bear(PhGpuCommandBuffer &commands, const Others &others,
                            const New &born, const PhParticleSettings &settings,
                            const Birth &birth) {
  if (others.count == 0)
    return true;
  Uniform u;
  const std::vector<uint32_t> entries = levelsOf(others.count);
  const auto levels = static_cast<uint32_t>(entries.size());
  uint32_t end = kHeadBytes;
  for (uint32_t level = 0; level < levels; ++level) {
    u.levels[level] = end;
    end += entries[level] * 4;
  }
  u.levels[levels] = end;
  if (!_impl->born || _impl->born->size() < end)
    return false;

  std::memcpy(u.fromOthers, birth.fromOthers.data(), sizeof(u.fromOthers));
  std::memcpy(u.emitter, birth.emitter.data(), sizeof(u.emitter));
  u.range[0] = others.first;
  u.range[1] = std::max(others.slots, 1u);
  u.range[2] = others.count;
  u.own[0] = born.slots;
  u.own[1] = birth.seed;
  u.own[2] = static_cast<uint32_t>(birth.event);
  u.own[3] = birth.colored ? 1 : 0;
  u.birth[0] = std::max(birth.count, 0.0f);
  u.birth[1] = birth.step;
  u.birth[2] = birth.inherit;
  u.birth[3] = birth.splashFrom;
  u.launch[0] = settings.speed.x() * birth.speedScale;
  u.launch[1] = settings.speed.y() * birth.speedScale;
  u.launch[2] = settings.spread * std::numbers::pi_v<float> / 180.0f;
  u.launch[3] = birth.splashReach;
  u.body[0] = settings.lifetime.x();
  u.body[1] = settings.lifetime.y();
  u.body[2] = settings.size.x();
  u.body[3] = settings.size.y();
  const auto put = [](float (&to)[4], const PhColor &color) {
    to[0] = color.r;
    to[1] = color.g;
    to[2] = color.b;
    to[3] = color.a;
  };
  put(u.colorA, settings.color);
  put(u.colorB, settings.colorTo);
  u.trail[0] = born.trailPoints;
  u.trail[1] = born.noted ? 1 : 0;
  u.trail[2] = levels;

  PhGpuBuffer *const tree[] = {_impl->born.get()};
  PhGpuBuffer *const from[] = {others.particles, others.notes, tree[0]};
  if (!run(commands, Pass::Count, u, std::span(from).first(2), tree,
           entries[0]))
    return false;
  for (uint32_t level = 1; level < levels; ++level) {
    u.trail[3] = level;
    if (!run(commands, Pass::Add, u, {}, tree, entries[level]))
      return false;
  }
  PhGpuBuffer *const to[] = {born.particles, born.trails, born.notes};
  return run(commands, Pass::Tally, u, {}, tree, 1) &&
         run(commands, Pass::Bear, u, from, to, born.slots);
}

void PhParticleEvents::release() { _impl->born.reset(); }
