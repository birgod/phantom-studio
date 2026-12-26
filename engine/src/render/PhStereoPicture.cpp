#include "render/PhStereoPicture.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>

namespace {

// One for each format a picture may be drawn in.
constexpr std::array kFormats{PhGpuTextureFormat::RGBA8,
                              PhGpuTextureFormat::RGBA16F,
                              PhGpuTextureFormat::RGBA32F};

PhScreenPasses &passes() {
  static PhScreenPasses all("PhStereoPicture",
                            {{"stereo_picture", 2, {kFormats[0]}},
                             {"stereo_picture", 2, {kFormats[1]}},
                             {"stereo_picture", 2, {kFormats[2]}}});
  return all;
}

std::optional<size_t> passFor(PhGpuTextureFormat format) {
  const auto found = std::ranges::find(kFormats, format);
  if (found == kFormats.end())
    return std::nullopt;
  return static_cast<size_t>(found - kFormats.begin());
}

// Must match stereo_picture.frag.hlsl's.
struct Block {
  int32_t params[4] = {};
  int32_t sizes[4] = {};
};

} // namespace

bool phHalvesPicture(PhStereoLayout layout) {
  return layout == PhStereoLayout::SideBySide ||
         layout == PhStereoLayout::OverUnder;
}

PhStereoPicture::PhStereoPicture() = default;
PhStereoPicture::~PhStereoPicture() = default;

bool PhStereoPicture::prepare(PhStereoLayout layout, bool squeezed,
                              const PhGpuTexture &into,
                              const PhColor &clearColor,
                              const PhPostProcessChain &chain) {
  const auto pass = passFor(into.format());
  if (layout == PhStereoLayout::None || !pass || !passes().prepare())
    return false;
  _layout = layout;
  _squeezed = squeezed && phHalvesPicture(layout);
  _size = {static_cast<int>(into.width()), static_cast<int>(into.height())};
  if (phHalvesPicture(layout) && !_squeezed) {
    int &halved = layout == PhStereoLayout::SideBySide ? _size.x() : _size.y();
    halved = std::max(1, halved / 2);
  }
  for (const bool right : {false, true}) {
    auto &eye = _eyes[right];
    if (!draws(right)) {
      eye.reset();
      continue;
    }
    if (!eye.get())
      eye = PhLease(std::make_shared<PhRenderTextureResource>());
    eye.get()->setSize(_size.x(), _size.y());
    eye.get()->setFormat(static_cast<PhRenderTextureFormat>(*pass));
    eye.get()->setClearColor(clearColor);
    eye.get()->postProcessChain().setToneMapping(chain.toneMapping());
    eye.get()->postProcessChain().setExposure(chain.exposure());
  }
  return true;
}

bool PhStereoPicture::draws(bool right) const {
  return _layout != PhStereoLayout::None &&
         _layout !=
             (right ? PhStereoLayout::LeftEye : PhStereoLayout::RightEye);
}

PhRenderTextureResource &PhStereoPicture::eye(bool right) const {
  return *_eyes[right].get();
}

bool PhStereoPicture::render(PhGpuCommandBuffer &commands, PhGpuTexture &into) {
  const auto pass = passFor(into.format());
  // Where only one is drawn it stands for both.
  PhGpuTexture *left = eye(!draws(false)).colorTarget();
  PhGpuTexture *right = eye(draws(true)).colorTarget();
  if (!pass || !left || !right)
    return false;
  const int width = static_cast<int>(into.width());
  const int height = static_cast<int>(into.height());
  Block block;
  block.params[0] = static_cast<int32_t>(_layout);
  block.params[1] = _squeezed ? 1 : 0;
  if (_layout == PhStereoLayout::SideBySide)
    block.params[2] = std::max(1, width / 2);
  else if (_layout == PhStereoLayout::OverUnder)
    block.params[3] = std::max(1, height / 2);
  block.sizes[0] = _size.x();
  block.sizes[1] = _size.y();
  return passes().draw(
      commands, *pass, {left, right}, {&into}, width, height,
      PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
}
