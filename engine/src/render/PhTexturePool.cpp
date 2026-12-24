#include "render/PhTexturePool.hpp"

#include "PhEngine.hpp"
#include "core/PhColor.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kKeptFor = std::chrono::seconds(3);

struct Pooled {
  std::shared_ptr<PhGpuTexture> texture;
  PhGpuSampleCount samples = PhGpuSampleCount::Count1;
  bool used = false;
  Clock::time_point lastUse;
};

struct Pool {
  std::mutex mutex;
  std::vector<std::shared_ptr<Pooled>> all;
  PhGpuServer *teardownServer = nullptr;

  void dropUnused() {
    const auto now = Clock::now();
    std::erase_if(all, [&](const auto &each) {
      return !each->used && now - each->lastUse > kKeptFor;
    });
  }
};

Pool &pool() {
  static Pool one;
  return one;
}

uint64_t bytesOf(const Pooled &each) {
  const uint64_t texel =
      each.texture->format() == PhGpuTextureFormat::RGBA16F ? 8 : 4;
  return (texel * each.texture->width() * each.texture->height())
         << static_cast<int>(each.samples);
}

} // namespace

PhTexturePool::Taken PhTexturePool::take(uint32_t width, uint32_t height,
                                         PhGpuTextureFormat format,
                                         PhGpuSampleCount samples) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device() || width == 0 || height == 0)
    return nullptr;
  Pool &shared = pool();
  std::lock_guard lock(shared.mutex);
  if (shared.teardownServer != server) {
    shared.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Pool &shared = pool();
      std::lock_guard lock(shared.mutex);
      shared.all.clear();
      shared.teardownServer = nullptr;
    });
  }
  shared.dropUnused();

  std::shared_ptr<Pooled> found;
  for (const auto &each : shared.all)
    if (!each->used && each->samples == samples &&
        each->texture->width() == width && each->texture->height() == height &&
        each->texture->format() == format && each->texture->isValid())
      found = each;
  if (!found) {
    auto made = server->device()->newTexture();
    made->setType(PhGpuTextureType::Texture2D);
    made->setFormat(format);
    made->setSize(width, height);
    made->setMipLevels(1);
    made->setSampleCount(samples);
    made->setUsage(samples == PhGpuSampleCount::Count1
                       ? PhGpuTextureUsage::ColorTarget |
                             PhGpuTextureUsage::Sampler
                       : PhGpuTextureUsage::ColorTarget);
    made->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    if (!made->create())
      return nullptr;
    found = std::make_shared<Pooled>();
    found->texture = std::move(made);
    found->samples = samples;
    shared.all.push_back(found);
  }
  found->used = true;
  found->lastUse = Clock::now();
  // Points at the texture, and gives it back instead of deleting it.
  return Taken(found->texture.get(), [found](PhGpuTexture *) {
    std::lock_guard lock(pool().mutex);
    found->used = false;
    found->lastUse = Clock::now();
  });
}

void PhTexturePool::dropUnused() {
  std::lock_guard lock(pool().mutex);
  pool().dropUnused();
}

uint64_t PhTexturePool::bytes() {
  std::lock_guard lock(pool().mutex);
  uint64_t sum = 0;
  for (const auto &each : pool().all)
    sum += bytesOf(*each);
  return sum;
}
