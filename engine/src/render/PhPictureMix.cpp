#include "render/PhPictureMix.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhTargetTerms.hpp"
#include "render/PhTexturePool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <utility>

namespace {

using PhPictureMix::Blend;

enum Kind : uint8_t {
  Over,
  Add,
  // A Multiply is two of them. With all premultiplied it is s * d
  // + s * (1 - its alpha) + d * (1 - the alpha of s): first d times what of
  // that goes with it, and then what is left. The alpha comes with the second.
  Dimmed,
  Behind,
  Screened, // s + d - s * d
  Excluded, // s + d - 2 * s * d
  Replace,
  Blurred,
  Smeared,
  KindCount
};

struct KindSource {
  const char *fragment;
  uint32_t samplers;
};
constexpr std::array<KindSource, KindCount> kSources = {{
    {"picture_mix", 2},
    {"picture_mix", 2},
    {"picture_mix", 2},
    {"picture_mix", 2},
    {"picture_mix", 2},
    {"picture_mix", 2},
    {"picture_blend", 3},
    {"picture_blur", 1},
    {"picture_smear", 1},
}};

// Must match picture_mix.frag.hlsl's MixBlock.
struct MixBlock {
  int32_t how[4];
  float share[4];
  float wipes[PhPictureMix::kMostWipes * 4][4];
  float shines[PhPictureMix::kMostShines * 4][4];
  int32_t places[4];
  float at[4];
  int32_t without[4];
};
// Must match picture_blur.frag.hlsl's BlurBlock.
struct BlurBlock {
  float along[4];
};

// Must match picture_smear.frag.hlsl's SmearBlock.
struct SmearBlock {
  float places[PhPictureMix::kMostMoments * 2][4];
  float goesOn[4];
  float size[4];
};

template <typename Block> std::span<const uint8_t> bytesOf(const Block &block) {
  return {reinterpret_cast<const uint8_t *>(&block), sizeof(block)};
}

struct PipelineKey {
  Kind kind;
  PhGpuTextureFormat format;
  PhGpuSampleCount samples;
  // Of the pass, which nothing here uses.
  PhGpuTextureFormat depthStencil = PhGpuTextureFormat::Unknown;
  auto operator<=>(const PipelineKey &) const = default;
};

// Of the whole process, and dropped at device teardown, which it outlives.
struct Cache {
  std::mutex mutex;
  std::map<std::string, std::unique_ptr<PhGpuShader>> shaders;
  std::map<PipelineKey, std::unique_ptr<PhGpuPipeline>> pipelines;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache one;
  return one;
}

struct Tools {
  PhGpuPipeline *pipeline = nullptr;
  PhGpuSampler *sampler = nullptr;
};

PhGpuShader *shaderOf(Cache &all, PhGpuDevice &device, const KindSource &from) {
  auto &made = all.shaders[from.fragment];
  if (made)
    return made.get();
  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(std::string("exe://shader/") +
                                            from.fragment + ".frag.spv")) {
    PH_LOG_ERROR("PhPictureMix: failed to load {}", from.fragment);
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(from.samplers);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return nullptr;
  made = std::move(shader);
  return made.get();
}

// None of them when any is missing.
Tools toolsFor(const PipelineKey &key) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return {};
  PhGpuDevice &device = *server->device();
  Cache &all = cache();
  std::lock_guard lock(all.mutex);
  if (all.teardownServer != server) {
    all.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Cache &all = cache();
      std::lock_guard lock(all.mutex);
      all.pipelines.clear();
      all.shaders.clear();
      all.sampler.reset();
      all.teardownServer = nullptr;
    });
  }
  if (!all.sampler) {
    auto sampler = device.newSampler();
    sampler->setMinFilter(PhGpuSamplerFilter::Linear);
    sampler->setMagFilter(PhGpuSamplerFilter::Linear);
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!sampler->create())
      return {};
    all.sampler = std::move(sampler);
  }
  auto &made = all.pipelines[key];
  if (!made) {
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shaderOf(all, device, kSources[key.kind]);
    if (!desc.shader)
      return {};
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = {key.format};
    desc.sampleCount = key.samples;
    desc.depthTestEnable = false;
    desc.depthWriteEnable = false;
    desc.depthAttachmentFormat = key.depthStencil;
    desc.blendEnable = key.kind < Replace;
    using Factor = PhGpuBlendFactor;
    desc.srcColorBlendFactor = desc.srcAlphaBlendFactor = Factor::One;
    desc.dstColorBlendFactor = desc.dstAlphaBlendFactor =
        Factor::OneMinusSrcAlpha;
    switch (key.kind) {
    case Add:
      desc.dstColorBlendFactor = Factor::One;
      // An 8-bit alpha ends at 1. A float one would go past it, and take away
      // what the picture is then drawn over.
      if (!phHoldsLinearLight(key.format))
        desc.dstAlphaBlendFactor = Factor::One;
      break;
    case Dimmed:
      desc.srcColorBlendFactor = desc.srcAlphaBlendFactor = Factor::Zero;
      desc.dstColorBlendFactor = Factor::SrcColor;
      desc.dstAlphaBlendFactor = Factor::One;
      break;
    case Behind:
      desc.srcColorBlendFactor = desc.srcAlphaBlendFactor =
          Factor::OneMinusDstAlpha;
      desc.dstColorBlendFactor = desc.dstAlphaBlendFactor = Factor::One;
      break;
    case Screened:
      desc.dstColorBlendFactor = Factor::OneMinusSrcColor;
      break;
    case Excluded:
      desc.srcColorBlendFactor = Factor::OneMinusDstColor;
      desc.dstColorBlendFactor = Factor::OneMinusSrcColor;
      break;
    default:
      break;
    }
    auto pipeline = device.newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhPictureMix: pipeline create failed");
      return {};
    }
    made = std::move(pipeline);
  }
  return {made.get(), all.sampler.get()};
}

PhPictureMix::Size sizeOf(const PhGpuTexture &texture) {
  return {texture.width(), texture.height()};
}

// Over all of `target`, from `source` alone. There is nothing outside of
// `area`.
template <typename Block>
bool pass(PhGpuCommandBuffer &commands, Kind kind, PhGpuTexture &source,
          PhGpuTexture &target, const Block &block,
          const PhPictureMix::Box &area) {
  const Tools tools =
      toolsFor({kind, target.format(), PhGpuSampleCount::Count1});
  if (!tools.pipeline)
    return false;
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clearColor = target.clearColor();
  if (!commands.beginRenderPass(&color, 1))
    return false;
  commands.setViewport({0.0f, 0.0f, static_cast<float>(target.width()),
                        static_cast<float>(target.height())});
  if (!area.empty()) {
    commands.setScissor({area.x0, area.y0, area.width(), area.height()});
    commands.bindGraphicsPipeline(*tools.pipeline);
    commands.bindFragmentSampler(0, source, *tools.sampler);
    commands.pushFragmentUniformData(0, bytesOf(block));
    commands.draw(3);
  }
  commands.endRenderPass();
  return true;
}

// Along one axis, or none with no sigma. `area` is where there is anything: of
// the source, and then of the target.
bool blurStep(PhGpuCommandBuffer &commands, PhGpuTexture &source,
              PhGpuTexture &target, int axis, float sigma,
              PhPictureMix::Box &area) {
  BlurBlock block{};
  if (sigma > 0.0f) {
    block.along[axis] =
        1.0f / static_cast<float>(axis == 0 ? source.width() : source.height());
    block.along[2] = sigma;
    block.along[3] = std::ceil(sigma * 3.0f);
  }
  const float reach = block.along[3];
  area =
      PhPictureMix::spread(area, sizeOf(source), sizeOf(target),
                           axis == 0 ? reach : 0.0f, axis == 1 ? reach : 0.0f);
  return pass(commands, Blurred, source, target, block, area);
}

void write(const PhPictureMix::Place &place, float (&into)[4][4]) {
  for (int row = 0; row < 2; ++row)
    for (int i = 0; i < 3; ++i)
      into[row][i] = place[static_cast<size_t>(row * 3 + i)];
}

std::array<float, 2> directionOf(float degrees) {
  const double turn = std::remainder(degrees, 360.0f) * std::numbers::pi / 180;
  return {static_cast<float>(std::cos(turn)),
          static_cast<float>(std::sin(turn))};
}

// That as long as makes one of the way from one side of it to the other.
std::array<float, 2> wayOver(const PhPictureMix::Extent &extent,
                             float degrees) {
  const auto [x, y] = directionOf(degrees);
  const float reach =
      std::max(std::abs(x) * extent.width + std::abs(y) * extent.height, 1e-6f);
  return {x / reach, y / reach};
}

// As the shader has it: how far along its way a place is, by its distance from
// the middle.
void write(const PhPictureMix::Wipe &wipe, float (&into)[4][4]) {
  using Kind = PhPictureMix::Wipe::Kind;
  write(wipe.place, into);
  into[0][3] = std::clamp(wipe.progress, 0.0f, 1.0f);
  into[1][3] = std::clamp(wipe.softness, 0.0f, 1.0f);
  const bool isAlong = wipe.kind == Kind::Straight || wipe.kind == Kind::Middle;
  const auto [x, y] =
      isAlong ? wayOver(wipe, wipe.angle) : directionOf(wipe.angle);
  float around = 0.0f;
  if (wipe.kind == Kind::Iris)
    around = 2.0f / std::max(std::hypot(wipe.width, wipe.height), 1e-6f);
  into[2][0] = x;
  into[2][1] = y;
  into[2][2] = around;
  into[2][3] = static_cast<float>(std::max(wipe.bands, 1));
  into[3][0] = static_cast<float>(wipe.kind);
  into[3][1] = wipe.isReversed ? 1.0f : 0.0f;
  into[3][2] = wipe.isLeaving ? 1.0f : 0.0f;
}

void write(const PhPictureMix::Shine &shine, float (&into)[4][4]) {
  write(shine.place, into);
  const float progress = std::clamp(shine.progress, 0.0f, 1.0f);
  const float band = std::clamp(shine.band, 0.0f, 1.0f);
  into[0][3] = progress * (1.0f + band) - 0.5f * band;
  into[1][3] = 0.5f * band;
  const auto [x, y] = wayOver(shine, shine.angle);
  into[2][0] = x;
  into[2][1] = y;
  into[2][2] = std::clamp(shine.softness, 0.0f, 1.0f);
  // It gets darker in the first part of the way, and light again in the last.
  constexpr float kPart = 0.25f;
  const float t = std::min({progress / kPart, (1.0f - progress) / kPart, 1.0f});
  into[2][3] = std::clamp(shine.dim, 0.0f, 1.0f) * t * t * (3.0f - 2.0f * t);
  into[3][0] = shine.color.r;
  into[3][1] = shine.color.g;
  into[3][2] = shine.color.b;
}

template <typename Each>
size_t writeAll(std::span<const Each> from, size_t most, float (*into)[4]) {
  const size_t count = std::min(from.size(), most);
  for (size_t i = 0; i < count; ++i) {
    float rows[4][4]{};
    write(from[i], rows);
    std::copy_n(&rows[0][0], 16, &into[i * 4][0]);
  }
  return count;
}

} // namespace

// ⚠️ Blends look at a signal. A product is the same in linear light, but for a
// sum that has to be worked out.
bool PhPictureMix::readsUnder(Blend blend, PhGpuTextureFormat format) {
  switch (blend) {
  case Blend::Normal:
  case Blend::Add:
  case Blend::Multiply:
    return false;
  case Blend::Screen:
  case Blend::Exclusion:
    return phHoldsLinearLight(format);
  default:
    return true;
  }
}

bool PhPictureMix::draw(PhGpuCommandBuffer &commands, const Mix &mix,
                        PhGpuTextureFormat format, PhGpuSampleCount samples) {
  const bool reads = readsUnder(mix.blend, format);
  const bool cuts = mix.matteMode != Matte::None;
  if (!mix.picture || (reads && !mix.under) || (cuts && !mix.matte))
    return false;
  const Kind kind = [&] {
    if (reads)
      return Replace;
    switch (mix.blend) {
    case Blend::Add:
      return Kind::Add;
    case Blend::Multiply:
      return Dimmed;
    case Blend::Screen:
      return Screened;
    case Blend::Exclusion:
      return Excluded;
    default:
      return Over;
    }
  }();
  const PhGpuTextureFormat depthStencil = commands.depthStencilFormat();
  const Tools tools = toolsFor({kind, format, samples, depthStencil});
  const Tools second = kind == Dimmed
                           ? toolsFor({Behind, format, samples, depthStencil})
                           : tools;
  if (!tools.pipeline || !second.pipeline)
    return false;
  commands.bindGraphicsPipeline(*tools.pipeline);
  commands.bindFragmentSampler(0, *mix.picture, *tools.sampler);
  commands.bindFragmentSampler(1, cuts ? *mix.matte : *mix.picture,
                               *tools.sampler);
  if (reads)
    commands.bindFragmentSampler(2, *mix.under, *tools.sampler);
  MixBlock block{{static_cast<int32_t>(mix.matteMode),
                  static_cast<int32_t>(mix.blend), phTargetTerms(format), 0},
                 {std::clamp(mix.opacity, 0.0f, 1.0f), 0.0f,
                  static_cast<float>(mix.paint), 0.0f},
                 {},
                 {}};
  block.how[3] =
      static_cast<int32_t>(writeAll(mix.wipes, kMostWipes, block.wipes));
  block.share[1] =
      static_cast<float>(writeAll(mix.shines, kMostShines, block.shines));
  block.places[0] = mix.at.x - mix.pictureAt.x;
  block.places[1] = mix.at.y - mix.pictureAt.y;
  block.places[2] = mix.at.x - mix.matteAt.x;
  block.places[3] = mix.at.y - mix.matteAt.y;
  block.at[0] = static_cast<float>(mix.at.x);
  block.at[1] = static_cast<float>(mix.at.y);
  if (mix.lit.width && mix.lit.height) {
    block.at[2] = 1.0f / static_cast<float>(mix.lit.width);
    block.at[3] = 1.0f / static_cast<float>(mix.lit.height);
    const int32_t without[] = {mix.without.x0, mix.without.y0, mix.without.x1,
                               mix.without.y1};
    std::ranges::copy(without, block.without);
  }
  block.share[3] = kind == Dimmed ? 1.0f : 0.0f;
  commands.pushFragmentUniformData(0, bytesOf(block));
  commands.draw(3);
  if (kind == Dimmed) {
    commands.bindGraphicsPipeline(*second.pipeline);
    block.share[3] = 0.0f;
    commands.pushFragmentUniformData(0, bytesOf(block));
    commands.draw(3);
  }
  return true;
}

PhPictureMix::Box PhPictureMix::spread(const Box &area, Size from, Size to,
                                       float x, float y) {
  if (area.empty())
    return {};
  // A pixel more than there can be at each end, for what is rounded.
  const auto side = [](int first, int last, uint32_t before, uint32_t after,
                       float reach) {
    const double scale = static_cast<double>(after) / before;
    const double most = after;
    return std::pair(
        static_cast<int>(std::clamp(
            std::floor((first - 1.0 - reach) * scale) - 1.0, 0.0, most)),
        static_cast<int>(std::clamp(
            std::ceil((last + 1.0 + reach) * scale) + 1.0, 0.0, most)));
  };
  const auto [x0, x1] = side(area.x0, area.x1, from.width, to.width, x);
  const auto [y0, y1] = side(area.y0, area.y1, from.height, to.height, y);
  return {x0, y0, x1, y1};
}

// A wide one is worked out on a smaller picture: nobody sees it, and it costs
// no more the wider it is. The steps between are finer than 8 bits, or a wide
// one would come out in bands.
bool PhPictureMix::blur(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                        PhGpuTexture &target, float sigma, Box *area) {
  Box all{0, 0, static_cast<int>(source.width()),
          static_cast<int>(source.height())};
  Box &seen = area ? *area : all;
  if (!std::isfinite(sigma) || sigma < 0.05f)
    return blurStep(commands, source, target, 0, 0.0f, seen);
  constexpr PhGpuTextureFormat kBetween = PhGpuTextureFormat::RGBA16F;
  uint32_t width = source.width(), height = source.height();
  PhTexturePool::Taken held;
  PhGpuTexture *from = &source;
  const auto step = [&](int axis, float reach) {
    auto to = PhTexturePool::take(width, height, kBetween);
    if (!to || !blurStep(commands, *from, *to, axis, reach, seen))
      return false;
    held = std::move(to);
    from = held.get();
    return true;
  };
  bool isSmaller = false;
  while (sigma > 4.0f && std::max(width, height) > 8) {
    width = std::max(1u, (width + 1) / 2);
    height = std::max(1u, (height + 1) / 2);
    sigma *= 0.5f;
    isSmaller = true;
    if (!step(0, 0.0f))
      return false;
  }
  // As wide as the picture itself: no more of it is there.
  sigma = std::min(sigma, 16.0f);
  if (!step(0, sigma))
    return false;
  if (!isSmaller)
    return blurStep(commands, *from, target, 1, sigma, seen);
  return step(1, sigma) && blurStep(commands, *from, target, 0, 0.0f, seen);
}

// As blur() goes about it: the steps to a smaller picture and back each take in
// what is next to a pixel, in ever larger ones.
int PhPictureMix::blurReach(float sigma) {
  if (!std::isfinite(sigma) || sigma <= 0.0f)
    return 0;
  sigma = std::min(sigma, 1e5f);
  float texel = 1.0f;
  while (sigma > 4.0f * texel)
    texel *= 2.0f;
  return static_cast<int>(std::ceil(3.0f * sigma + 4.0f * texel)) + 2;
}

bool PhPictureMix::smear(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                         PhGpuTexture &target, std::span<const Place> moments,
                         size_t all, const std::array<bool, 4> &goesOn,
                         const Box &area) {
  if (moments.size() > kMostMoments || all < moments.size() || all == 0)
    return false;
  const auto width = static_cast<float>(source.width());
  const auto height = static_cast<float>(source.height());
  SmearBlock block{};
  for (size_t i = 0; i < moments.size(); ++i)
    for (size_t j = 0; j < 3; ++j) {
      block.places[i * 2][j] = moments[i][j] / width;
      block.places[i * 2 + 1][j] = moments[i][j + 3] / height;
    }
  for (size_t i = 0; i < goesOn.size(); ++i)
    block.goesOn[i] = goesOn[i] ? 1.0f : 0.0f;
  block.size[0] = width;
  block.size[1] = height;
  block.size[2] = static_cast<float>(moments.size());
  block.size[3] = 1.0f / static_cast<float>(all);
  return pass(commands, Smeared, source, target, block, area);
}
