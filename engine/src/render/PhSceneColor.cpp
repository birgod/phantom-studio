#include "render/PhSceneColor.hpp"

#include "PhEngine.hpp"
#include "core/PhColor.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <bit>
#include <mutex>
#include <utility>

namespace {

// Of the sizes a program shows at once, more than these are made anew.
constexpr size_t kSizesKept = 4;

// For the whole process; dropped at device teardown, which it outlives.
struct SamplerCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

SamplerCache &samplerCache() {
  static SamplerCache cache;
  return cache;
}

} // namespace

PhSceneColor::PhSceneColor() = default;
PhSceneColor::~PhSceneColor() = default;

bool PhSceneColor::take(PhGpuCommandBuffer &commands, PhGpuTexture &color,
                        const PhGpuScissor *area) {
  _taken = nullptr;
  const PhGpuScissor from =
      area ? *area
           : PhGpuScissor{0, 0, static_cast<int32_t>(color.width()),
                          static_cast<int32_t>(color.height())};
  if (from.w <= 0 || from.h <= 0)
    return false;
  const auto width = static_cast<uint32_t>(from.w);
  const auto height = static_cast<uint32_t>(from.h);
  // Just as large: the smaller copies blend all there is.
  const auto found = std::ranges::find_if(_textures, [&](const auto &texture) {
    return texture->width() == width && texture->height() == height &&
           texture->format() == color.format();
  });
  if (found != _textures.end()) {
    std::rotate(found, std::next(found), _textures.end());
  } else {
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!server || !server->device())
      return false;
    auto made = server->device()->newTexture();
    made->setType(PhGpuTextureType::Texture2D);
    made->setFormat(color.format());
    made->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
    made->setSize(width, height);
    made->setMipLevels(std::bit_width(std::max(width, height)));
    if (!made->create())
      return false;
    if (_textures.size() == kSizesKept)
      _textures.erase(_textures.begin());
    _textures.push_back(std::move(made));
  }
  PhGpuTexture &into = *_textures.back();
  commands.blitTexture(color, into, 0, 0, from.w, from.h, PhColor(), from.x,
                       from.y, from.w, from.h);
  commands.generateMipmaps(into);
  _taken = &into;
  return true;
}

PhGpuSampler *PhSceneColor::sampler() {
  SamplerCache &cache = samplerCache();
  std::lock_guard lock(cache.mutex);
  if (cache.sampler)
    return cache.sampler.get();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      SamplerCache &dropped = samplerCache();
      std::lock_guard dropping(dropped.mutex);
      dropped.sampler.reset();
      dropped.teardownServer = nullptr;
    });
  }
  auto sampler = server->device()->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return nullptr;
  cache.sampler = std::move(sampler);
  return cache.sampler.get();
}
