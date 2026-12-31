#include "render/PhShadowAtlas.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <functional>

namespace {

// Where `blocks` go in an atlas `side` units across, the largest maps first and
// otherwise in their order: each to the first corner it fits at. False where
// one does not, which is left without a place.
bool pack(std::span<const PhShadowAtlas::Block> blocks, int side,
          std::vector<PhShadowAtlas::Place> &out) {
  constexpr int kUnit = PhShadowAtlas::Unit;
  out.assign(blocks.size(), {});
  std::vector<size_t> order;
  for (size_t i = 0; i < blocks.size(); ++i)
    if (blocks[i].across > 0 && blocks[i].down > 0)
      order.push_back(i);
  std::ranges::stable_sort(order, std::greater<>(),
                           [&](size_t i) { return blocks[i].size; });
  std::vector<bool> taken(static_cast<size_t>(side) * side, false);
  const auto isFree = [&](int x, int y, int w, int h) {
    for (int row = y; row < y + h; ++row)
      for (int column = x; column < x + w; ++column)
        if (taken[static_cast<size_t>(row) * side + column])
          return false;
    return true;
  };
  bool all = true;
  for (const size_t i : order) {
    const int w = blocks[i].across * blocks[i].size / kUnit;
    const int h = blocks[i].down * blocks[i].size / kUnit;
    bool found = false;
    for (int y = 0; y + h <= side && !found; ++y)
      for (int x = 0; x + w <= side && !found; ++x) {
        if (!isFree(x, y, w, h))
          continue;
        found = true;
        out[i] = {x * kUnit, y * kUnit, blocks[i].size};
        for (int row = y; row < y + h; ++row)
          for (int column = x; column < x + w; ++column)
            taken[static_cast<size_t>(row) * side + column] = true;
      }
    all = all && found;
  }
  return all;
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
  int size = 0;
};

PhShadowAtlas::PhShadowAtlas() : _impl(std::make_unique<Impl>()) {}
PhShadowAtlas::~PhShadowAtlas() = default;

bool PhShadowAtlas::place(std::span<const Block> blocks,
                          std::vector<Place> &out) {
  std::vector<Block> asked(blocks.begin(), blocks.end());
  int largest = 0;
  for (Block &each : asked) {
    each.size = std::clamp(each.size / Unit * Unit, Unit, LargestMap);
    if (each.across > 0 && each.down > 0)
      largest = std::max(largest, each.size);
  }
  if (largest == 0) {
    out.assign(blocks.size(), {});
    return isValid();
  }

  // Never smaller than it is, for that throws away every map in it.
  int size = isValid() ? _impl->size : MapSize;
  while (!pack(asked, size / Unit, out)) {
    if (size < LargestSize) {
      size += MapSize;
      continue;
    }
    // Too much for the largest there may be: those that ask for more than the
    // usual get less.
    if (largest <= MapSize)
      break;
    const int less = std::max(largest / 2 / Unit * Unit, MapSize);
    for (Block &each : asked)
      each.size = std::min(each.size, less);
    largest = less;
  }
  if (isValid() && size == _impl->size)
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  const auto atlasSize = static_cast<uint32_t>(size);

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
  _impl->size = size;
  return true;
}

PhGpuTexture *PhShadowAtlas::depthTexture() const { return _impl->depth.get(); }
PhGpuTexture *PhShadowAtlas::colorTexture() const { return _impl->color.get(); }
PhGpuTexture *PhShadowAtlas::keptTexture() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!_impl->kept && isValid() && server && server->device())
    _impl->kept =
        makeDepth(*server->device(), static_cast<uint32_t>(_impl->size));
  return _impl->kept.get();
}
PhGpuSampler *PhShadowAtlas::sampler() const { return _impl->sampler.get(); }
int PhShadowAtlas::size() const { return _impl->size; }

bool PhShadowAtlas::isValid() const {
  return _impl->depth && _impl->depth->isValid() && _impl->color &&
         _impl->color->isValid() && _impl->sampler && _impl->sampler->isValid();
}

void PhShadowAtlas::invalidate() {
  _impl->depth.reset();
  _impl->kept.reset();
  _impl->color.reset();
  _impl->sampler.reset();
  _impl->size = 0;
}
