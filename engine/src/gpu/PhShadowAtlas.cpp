#include "PhShadowAtlas.hpp"
#include "PhEngine.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhLog.hpp"

namespace {

// 2x2 tiles of 1024, which is enough resolution for a light covering a scene
// of ordinary size without making the atlas a notable allocation.
constexpr int AtlasSize = 2048;
constexpr uint32_t TilesPerSide = 2;
constexpr int TileSize = AtlasSize / static_cast<int>(TilesPerSide);

static_assert(TilesPerSide * TilesPerSide >= PhShadowAtlas::MaxShadowCasters,
              "the atlas must have a tile for every caster it admits");

} // namespace

struct PhShadowAtlas::Impl {
  std::unique_ptr<PhGpuTexture> depth;
  std::unique_ptr<PhGpuTexture> color;
  std::unique_ptr<PhGpuSampler> sampler;
  uint32_t allocated = 0;
};

PhShadowAtlas::PhShadowAtlas() : _impl(std::make_unique<Impl>()) {}
PhShadowAtlas::~PhShadowAtlas() = default;

bool PhShadowAtlas::ensureCreated() {
  if (isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto depth = device->newTexture();
  depth->setType(PhGpuTextureType::Texture2D);
  depth->setFormat(PhGpuTextureFormat::D32F);
  // Sampled as well as written: the shading pass reads it back to decide what
  // the light reaches.
  depth->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                  PhGpuTextureUsage::Sampler);
  depth->setSize(AtlasSize, AtlasSize);
  depth->setMipLevels(1);
  if (!depth->create()) {
    PH_LOG_ERROR("PhShadowAtlas: depth target create failed");
    return false;
  }

  auto color = device->newTexture();
  color->setType(PhGpuTextureType::Texture2D);
  color->setFormat(PhGpuTextureFormat::R8);
  color->setUsage(PhGpuTextureUsage::ColorTarget);
  color->setSize(AtlasSize, AtlasSize);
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
  _impl->color = std::move(color);
  _impl->sampler = std::move(sampler);
  return true;
}

void PhShadowAtlas::resetAllocation() { _impl->allocated = 0; }

bool PhShadowAtlas::allocateTile(uint32_t &tileIndex) {
  if (_impl->allocated >= MaxShadowCasters)
    return false;
  tileIndex = _impl->allocated++;
  return true;
}

void PhShadowAtlas::tileViewport(uint32_t tileIndex, int &x, int &y,
                                 int &size) const {
  x = static_cast<int>(tileIndex % TilesPerSide) * TileSize;
  y = static_cast<int>(tileIndex / TilesPerSide) * TileSize;
  size = TileSize;
}

void PhShadowAtlas::tileUvRect(uint32_t tileIndex, float &u, float &v,
                               float &extent) const {
  int x = 0;
  int y = 0;
  int size = 0;
  tileViewport(tileIndex, x, y, size);
  u = static_cast<float>(x) / static_cast<float>(AtlasSize);
  v = static_cast<float>(y) / static_cast<float>(AtlasSize);
  extent = static_cast<float>(size) / static_cast<float>(AtlasSize);
}

PhGpuTexture *PhShadowAtlas::depthTexture() const { return _impl->depth.get(); }
PhGpuTexture *PhShadowAtlas::colorTexture() const { return _impl->color.get(); }
PhGpuSampler *PhShadowAtlas::sampler() const { return _impl->sampler.get(); }
int PhShadowAtlas::size() const { return AtlasSize; }

bool PhShadowAtlas::isValid() const {
  return _impl->depth && _impl->depth->isValid() && _impl->color &&
         _impl->color->isValid() && _impl->sampler && _impl->sampler->isValid();
}

void PhShadowAtlas::invalidate() {
  _impl->depth.reset();
  _impl->color.reset();
  _impl->sampler.reset();
  _impl->allocated = 0;
}
