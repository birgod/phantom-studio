#include "render/PhUvPicture.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhToneMapping.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace {

constexpr auto kWays = PhGpuTextureFormat::RGBA16F;

// One for each format a picture may be drawn in, then the border's.
constexpr std::array kFormats{PhGpuTextureFormat::RGBA8,
                              PhGpuTextureFormat::RGBA16F,
                              PhGpuTextureFormat::RGBA32F};
constexpr size_t kWayPass = kFormats.size();

PhScreenPasses &passes() {
  static PhScreenPasses all("PhUvPicture", {{"uv_picture", 2, {kFormats[0]}},
                                            {"uv_picture", 2, {kFormats[1]}},
                                            {"uv_picture", 2, {kFormats[2]}},
                                            {"uv_ways", 2, {kWays}}});
  return all;
}

std::optional<size_t> passFor(PhGpuTextureFormat format) {
  const auto found = std::ranges::find(kFormats, format);
  if (found == kFormats.end())
    return std::nullopt;
  return static_cast<size_t>(found - kFormats.begin());
}

// Must match uv_picture.frag.hlsl's and uv_ways.frag.hlsl's.
struct Block {
  int32_t sizes[4] = {};
  int32_t params[4] = {};
  float background[4] = {};
};

} // namespace

PhUvPicture::PhUvPicture() = default;
PhUvPicture::~PhUvPicture() = default;

bool PhUvPicture::prepare(const PhGpuTexture &into,
                          const PhPostProcessChain &chain) {
  const auto pass = passFor(into.format());
  if (!pass || !passes().prepare())
    return false;
  if (!_picture.get())
    _picture = PhLease(std::make_shared<PhRenderTextureResource>());
  PhRenderTextureResource &picture = *_picture.get();
  picture.setSize(static_cast<int>(into.width()),
                  static_cast<int>(into.height()));
  picture.setFormat(static_cast<PhRenderTextureFormat>(*pass));
  // What is see-through is what nothing covers.
  picture.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  picture.postProcessChain().setToneMapping(chain.toneMapping());
  picture.postProcessChain().setExposure(chain.exposure());
  return true;
}

PhRenderTextureResource &PhUvPicture::picture() const {
  return *_picture.get();
}

bool PhUvPicture::render(PhGpuCommandBuffer &commands, const Finish &finish,
                         PhGpuTexture &into) {
  const auto pass = passFor(into.format());
  PhGpuTexture *const drawn = picture().colorTarget();
  if (!pass || !drawn)
    return false;
  const auto width = into.width();
  const auto height = into.height();
  const int border = std::clamp(finish.border, 0, MostBorder);
  // A pixel of it where there is none: the pass reads it all the same.
  for (auto &ways : _ways)
    if (!PhScreenPasses::ensure(ways, kWays, border > 0 ? width : 1,
                                border > 0 ? height : 1))
      return false;

  Block block;
  block.sizes[0] = static_cast<int32_t>(width);
  block.sizes[1] = static_cast<int32_t>(height);
  block.sizes[2] = border;
  block.params[0] = finish.flipsX ? 1 : 0;
  block.params[1] = finish.flipsY ? 1 : 0;
  const PhColor &back = finish.background;
  const float gamma = phHoldsLinearLight(into.format()) ? 2.2f : 1.0f;
  block.background[0] = std::pow(back.r, gamma) * back.a;
  block.background[1] = std::pow(back.g, gamma) * back.a;
  block.background[2] = std::pow(back.b, gamma) * back.a;
  block.background[3] = back.a;
  const auto draw = [&](size_t which, PhGpuTexture &from, PhGpuTexture &to) {
    return passes().draw(
        commands, which, {drawn, &from}, {&to}, static_cast<int>(width),
        static_cast<int>(height),
        PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  };

  size_t last = 0;
  if (border > 0) {
    if (!draw(kWayPass, *_ways[1], *_ways[0]))
      return false;
    // Half as far each time, and once more next to it, which the way there may
    // have missed.
    std::vector<int32_t> steps;
    for (auto step =
             static_cast<int32_t>(std::bit_ceil(static_cast<unsigned>(border)));
         step > 0; step /= 2)
      steps.push_back(step);
    steps.push_back(1);
    for (const int32_t step : steps) {
      block.sizes[3] = step;
      if (!draw(kWayPass, *_ways[last], *_ways[1 - last]))
        return false;
      last = 1 - last;
    }
  }
  return draw(*pass, *_ways[last], into);
}
