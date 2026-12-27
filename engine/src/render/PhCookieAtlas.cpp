#include "render/PhCookieAtlas.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>

namespace {

uint32_t tilesPerSideFor(uint32_t count) {
  uint32_t side = 1;
  while (side * side < count)
    ++side;
  return side;
}

} // namespace

struct PhCookieAtlas::Impl {
  std::unique_ptr<PhGpuTexture> texture;
  std::unique_ptr<PhGpuSampler> sampler;
  uint32_t tilesPerSide = 0;
  uint32_t allocated = 0;

  int atlasSize() const {
    return static_cast<int>(tilesPerSide) * PhCookieAtlas::TileSize;
  }
};

PhCookieAtlas::PhCookieAtlas() : _impl(std::make_unique<Impl>()) {}
PhCookieAtlas::~PhCookieAtlas() = default;

bool PhCookieAtlas::beginFrame(uint32_t cookieCount, bool smaller) {
  _impl->allocated = 0;

  // One tile even when nothing projects an image: the surface shaders declare
  // the sampler unconditionally, and an unbound sampler is a crash rather than
  // a black pixel.
  const uint32_t wanted = cookieCount > 0 ? cookieCount : 1;
  const uint32_t maxSide = tilesPerSideFor(MaxCookies);
  uint32_t side = tilesPerSideFor(wanted);
  if (side > maxSide)
    side = maxSide;

  const uint32_t levels = smaller ? 1 + SmallerLevels : 1;
  if (isValid() && side <= _impl->tilesPerSide &&
      levels <= _impl->texture->mipLevels())
    return true;
  if (isValid())
    side = std::max(side, _impl->tilesPerSide);

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  const uint32_t atlasSize = side * static_cast<uint32_t>(TileSize);

  auto texture = device->newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  // Float, so a picture of linear light (an HDR video, a float render
  // texture) goes in with its highlights; one for display goes in as it is,
  // and the light says which each tile holds (PhLightMapPlacement).
  texture->setFormat(PhGpuTextureFormat::RGBA16F);
  // Blitted into, sampled out of.
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(atlasSize, atlasSize);
  texture->setMipLevels(
      isValid() ? std::max(levels, _impl->texture->mipLevels()) : levels);
  // The baker's first blit clears the atlas to this.
  texture->setClearColor(PhColor::Transparent);
  if (!texture->create()) {
    PH_LOG_ERROR("PhCookieAtlas: texture create failed");
    return false;
  }

  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  // Clamped, so a point just outside a source's frame reads that frame's edge
  // rather than the neighbouring tile's image.
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create()) {
    PH_LOG_ERROR("PhCookieAtlas: sampler create failed");
    return false;
  }

  _impl->texture = std::move(texture);
  _impl->sampler = std::move(sampler);
  _impl->tilesPerSide = side;
  return true;
}

bool PhCookieAtlas::allocateTile(uint32_t &tileIndex) {
  if (_impl->allocated >= tileCapacity())
    return false;
  tileIndex = _impl->allocated++;
  return true;
}

void PhCookieAtlas::tileViewport(uint32_t tileIndex, int &x, int &y,
                                 int &size) const {
  const uint32_t side = _impl->tilesPerSide > 0 ? _impl->tilesPerSide : 1;
  x = static_cast<int>(tileIndex % side) * TileSize;
  y = static_cast<int>(tileIndex / side) * TileSize;
  size = TileSize;
}

void PhCookieAtlas::tileUvRect(uint32_t tileIndex, float &u, float &v,
                               float &extent) const {
  int x = 0;
  int y = 0;
  int size = 0;
  tileViewport(tileIndex, x, y, size);
  const auto atlas = static_cast<float>(_impl->atlasSize());
  if (atlas <= 0.0f) {
    u = 0.0f;
    v = 0.0f;
    extent = 1.0f;
    return;
  }
  u = static_cast<float>(x) / atlas;
  v = static_cast<float>(y) / atlas;
  extent = static_cast<float>(size) / atlas;
}

uint32_t PhCookieAtlas::tileCapacity() const {
  return _impl->tilesPerSide * _impl->tilesPerSide;
}

PhGpuTexture *PhCookieAtlas::texture() const { return _impl->texture.get(); }
PhGpuSampler *PhCookieAtlas::sampler() const { return _impl->sampler.get(); }
int PhCookieAtlas::size() const { return _impl->atlasSize(); }

bool PhCookieAtlas::isValid() const {
  return _impl->texture && _impl->texture->isValid() && _impl->sampler &&
         _impl->sampler->isValid();
}

void PhCookieAtlas::invalidate() {
  _impl->texture.reset();
  _impl->sampler.reset();
  _impl->tilesPerSide = 0;
  _impl->allocated = 0;
}
