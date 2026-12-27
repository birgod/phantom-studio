#include "render/PhShadowAtlas.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"

namespace {

// Square grids only, so a tile index maps to a rectangle with a divide.
uint32_t tilesPerSideFor(uint32_t mapCount) {
  uint32_t side = 1;
  while (side * side < mapCount)
    ++side;
  return side;
}

std::unique_ptr<PhGpuTexture> makeDepth(PhGpuDevice &device, uint32_t size) {
  auto depth = device.newTexture();
  depth->setType(PhGpuTextureType::Texture2D);
  depth->setFormat(PhGpuTextureFormat::D32F);
  // Sampled as well as written: the shading pass reads it back to decide what
  // the light reaches, or what the projector can see.
  depth->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                  PhGpuTextureUsage::Sampler);
  depth->setSize(size, size);
  depth->setMipLevels(1);
  if (!depth->create())
    return nullptr;
  return depth;
}

} // namespace

struct PhShadowAtlas::Impl {
  std::unique_ptr<PhGpuTexture> depth;
  std::unique_ptr<PhGpuTexture> kept;
  std::unique_ptr<PhGpuTexture> color;
  std::unique_ptr<PhGpuSampler> sampler;
  uint32_t tilesPerSide = 0;
  uint32_t allocated = 0;

  int atlasSize() const {
    return static_cast<int>(tilesPerSide) * PhShadowAtlas::TileSize;
  }
};

PhShadowAtlas::PhShadowAtlas() : _impl(std::make_unique<Impl>()) {}
PhShadowAtlas::~PhShadowAtlas() = default;

bool PhShadowAtlas::beginFrame(uint32_t mapCount) {
  _impl->allocated = 0;
  if (mapCount == 0)
    return isValid();

  const uint32_t maxSide = tilesPerSideFor(MaxMaps);
  uint32_t side = tilesPerSideFor(mapCount);
  if (side > maxSide)
    side = maxSide;

  // Never shrink: a scene that needed the tiles once usually needs them again,
  // and rebuilding the texture throws away every map in it.
  if (isValid() && side <= _impl->tilesPerSide)
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  const uint32_t atlasSize = side * static_cast<uint32_t>(TileSize);

  auto depth = makeDepth(*device, atlasSize);
  if (!depth) {
    PH_LOG_ERROR("PhShadowAtlas: depth target create failed");
    return false;
  }

  auto color = device->newTexture();
  color->setType(PhGpuTextureType::Texture2D);
  color->setFormat(PhGpuTextureFormat::R8);
  color->setUsage(PhGpuTextureUsage::ColorTarget);
  color->setSize(atlasSize, atlasSize);
  color->setMipLevels(1);
  if (!color->create()) {
    PH_LOG_ERROR("PhShadowAtlas: colour target create failed");
    return false;
  }

  auto sampler = device->newSampler();
  // Nearest, and compared by hand in the shader. Filtering depth values before
  // the comparison averages distances, not visibilities, which softens nothing
  // and biases everything.
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create()) {
    PH_LOG_ERROR("PhShadowAtlas: sampler create failed");
    return false;
  }

  _impl->depth = std::move(depth);
  _impl->kept.reset();
  _impl->color = std::move(color);
  _impl->sampler = std::move(sampler);
  _impl->tilesPerSide = side;
  return true;
}

bool PhShadowAtlas::allocateTile(uint32_t &tileIndex) {
  if (_impl->allocated >= tileCapacity())
    return false;
  tileIndex = _impl->allocated++;
  return true;
}

void PhShadowAtlas::tileViewport(uint32_t tileIndex, int &x, int &y,
                                 int &size) const {
  const uint32_t side = _impl->tilesPerSide > 0 ? _impl->tilesPerSide : 1;
  x = static_cast<int>(tileIndex % side) * TileSize;
  y = static_cast<int>(tileIndex / side) * TileSize;
  size = TileSize;
}

void PhShadowAtlas::tileUvRect(uint32_t tileIndex, float &u, float &v,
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

uint32_t PhShadowAtlas::tilesPerSide() const { return _impl->tilesPerSide; }

uint32_t PhShadowAtlas::tileCapacity() const {
  return _impl->tilesPerSide * _impl->tilesPerSide;
}

PhGpuTexture *PhShadowAtlas::depthTexture() const { return _impl->depth.get(); }
PhGpuTexture *PhShadowAtlas::colorTexture() const { return _impl->color.get(); }
PhGpuTexture *PhShadowAtlas::keptTexture() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!_impl->kept && isValid() && server && server->device())
    _impl->kept =
        makeDepth(*server->device(), static_cast<uint32_t>(_impl->atlasSize()));
  return _impl->kept.get();
}
PhGpuSampler *PhShadowAtlas::sampler() const { return _impl->sampler.get(); }
int PhShadowAtlas::size() const { return _impl->atlasSize(); }

bool PhShadowAtlas::isValid() const {
  return _impl->depth && _impl->depth->isValid() && _impl->color &&
         _impl->color->isValid() && _impl->sampler && _impl->sampler->isValid();
}

void PhShadowAtlas::invalidate() {
  _impl->depth.reset();
  _impl->kept.reset();
  _impl->color.reset();
  _impl->sampler.reset();
  _impl->tilesPerSide = 0;
  _impl->allocated = 0;
}
