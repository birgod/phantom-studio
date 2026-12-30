#include "render/PhStereoPanorama.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhProjection3d.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegree = kPi / 180.0f;

// Up to the first the eyes are as far apart as they are; from there they come
// together, and from the second on they are one.
constexpr float kApartTo = 45.0f * kDegree;
constexpr float kTogetherFrom = 80.0f * kDegree;

// Round what is looked up in a tile, for what is moved and what is blended.
constexpr int kMargin = 4;
constexpr uint32_t kLargestTexture = 16384;

// Must match stereo_panorama.frag.hlsl's.
constexpr int kMostSteps = PhStereoPanorama::MostViews / 4;
constexpr size_t kMostRings = 1 + 2 * kMostSteps;

struct RingBlock {
  float look[4] = {};  // the eyes' share, sine and cosine of the tilt, how many
  float frame[4] = {}; // left and bottom edge, and one over the size
  float tile[4] = {};  // the first one's place and size, in pixels
  float row[4] = {};   // how many beside each other
};

struct Block {
  float params[4] = {};  // layout, steps, eye to the side, convergence
  float heights[4] = {}; // where the eyes begin to and have come together,
                         // what a depth is made a distance with
  float clearColor[4] = {};
  RingBlock rings[kMostRings];
};

PhScreenPasses &passes() {
  static PhScreenPasses all(
      "PhStereoPanorama",
      {{"stereo_panorama", 2, {PhPostProcessChain::HdrFormat}}});
  return all;
}

// Views at one height all round, looking between two others.
struct Ring {
  float share = 1.0f; // of the way from the middle to where the eye is
  float tilt = 0.0f;
  int count = 1;
  // Of the picture, one away.
  float left = 0.0f, right = 0.0f, bottom = 0.0f, top = 0.0f;
  int width = 0, height = 0;
  int x = 0, y = 0, perRow = 1;
};

PhVector3f towards(float turn) {
  return {std::sin(turn), 0.0f, std::cos(turn)};
}
PhVector3f besideOf(float turn) {
  return {std::cos(turn), 0.0f, -std::sin(turn)};
}

Ring ringBetween(float low, float high, float share, float tilt, int count) {
  Ring ring{.share = share, .tilt = tilt, .count = count};
  ring.left = ring.bottom = 1e9f;
  ring.right = ring.top = -1e9f;
  const float half = kPi / static_cast<float>(count);
  constexpr int kSteps = 16;
  for (int i = 0; i <= kSteps; ++i)
    for (int j = 0; j <= kSteps; ++j) {
      const float turn = half * (2.0f * static_cast<float>(i) / kSteps - 1.0f);
      const float height = low + (high - low) * static_cast<float>(j) /
                                     static_cast<float>(kSteps);
      const float ahead = std::cos(height) * std::cos(turn);
      const float up = std::sin(height);
      const float along = ahead * std::cos(tilt) + up * std::sin(tilt);
      const float x = std::cos(height) * std::sin(turn) / along;
      const float y = (up * std::cos(tilt) - ahead * std::sin(tilt)) / along;
      ring.left = std::min(ring.left, x);
      ring.right = std::max(ring.right, x);
      ring.bottom = std::min(ring.bottom, y);
      ring.top = std::max(ring.top, y);
    }
  return ring;
}

// The one round the horizon, those above it from the lowest, and those below it
// from the highest. The eyes come together in as many steps as leave no more
// between two rings than there is between two views of one.
std::vector<Ring> ringsOf(int steps) {
  const auto heightOf = [&](float share) {
    return kTogetherFrom - (kTogetherFrom - kApartTo) * share;
  };
  const auto edge = [&](int step) { // between it and the next further apart
    return heightOf((static_cast<float>(step) + 0.5f) /
                    static_cast<float>(steps));
  };
  std::vector<Ring> rings;
  const float level = edge(steps - 1);
  rings.push_back(ringBetween(-level, level, 1.0f, 0.0f, 4 * steps));
  for (const bool below : {false, true}) {
    for (int step = steps - 1; step > 0; --step) {
      const float low = edge(step);
      const float high = edge(step - 1);
      const float tilt = 0.5f * (low + high);
      const float share = static_cast<float>(step) / static_cast<float>(steps);
      rings.push_back(below ? ringBetween(-high, -low, share, -tilt, 4 * step)
                            : ringBetween(low, high, share, tilt, 4 * step));
    }
    const float low = edge(0);
    const float pole = 0.5f * kPi;
    rings.push_back(below ? ringBetween(-pole, -low, 0.0f, -pole, 1)
                          : ringBetween(low, pole, 0.0f, pole, 1));
  }
  return rings;
}

// Gives every view its place, with `scale` pixels to what is as large as it is
// away. The size of it all.
PhVector2i lay(std::vector<Ring> &rings, float scale) {
  int widest = 0;
  for (Ring &ring : rings) {
    ring.width = static_cast<int>(std::ceil((ring.right - ring.left) * scale)) +
                 2 * kMargin;
    ring.height =
        static_cast<int>(std::ceil((ring.top - ring.bottom) * scale)) +
        2 * kMargin;
    widest = std::max(widest, ring.width * ring.count);
  }
  const int limit = std::min(widest, static_cast<int>(kLargestTexture));
  PhVector2i size(0, 0);
  int x = 0, y = 0, tallest = 0;
  for (Ring &ring : rings) {
    ring.perRow = std::clamp(limit / ring.width, 1, ring.count);
    const int rows = (ring.count + ring.perRow - 1) / ring.perRow;
    // Beside the one before, if all of it goes there.
    if (x + ring.width * ring.perRow > limit) {
      y += tallest;
      x = tallest = 0;
    }
    ring.x = x;
    ring.y = y;
    x += ring.width * ring.perRow;
    tallest = std::max(tallest, ring.height * rows);
    size = {std::max(size.x(), x), std::max(size.y(), y + tallest)};
  }
  return size;
}

} // namespace

struct PhStereoPanorama::Impl {
  Setting setting;
  int steps = 0;
  std::vector<Ring> plan;  // as they have to be
  std::vector<Ring> rings; // and laid into the picture, in whole pixels
  std::unique_ptr<PhGpuTexture> color;
  std::unique_ptr<PhGpuTexture> depth;

  bool ensure(const PhVector2i &size, const PhColor &clearColor);
};

bool PhStereoPanorama::Impl::ensure(const PhVector2i &size,
                                    const PhColor &clearColor) {
  const auto width = static_cast<uint32_t>(size.x());
  const auto height = static_cast<uint32_t>(size.y());
  if (color && color->isValid() && depth && depth->isValid() &&
      color->width() == width && color->height() == height &&
      color->clearColor() == clearColor)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  color.reset();
  depth.reset();
  const auto make = [&](PhGpuTextureFormat format, PhGpuTextureUsage usage) {
    auto texture = server->device()->newTexture();
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(format);
    texture->setUsage(usage | PhGpuTextureUsage::Sampler);
    texture->setSize(width, height);
    texture->setMipLevels(1);
    texture->setClearColor(clearColor);
    if (!texture->create())
      texture.reset();
    return texture;
  };
  color = make(PhPostProcessChain::HdrFormat, PhGpuTextureUsage::ColorTarget);
  depth = make(PhGpuTextureFormat::D32F, PhGpuTextureUsage::DepthStencilTarget);
  if (color && depth)
    return true;
  PH_LOG_ERROR("PhStereoPanorama: could not make a {} by {} target", width,
               height);
  return false;
}

PhStereoPanorama::PhStereoPanorama() : _impl(std::make_unique<Impl>()) {}
PhStereoPanorama::~PhStereoPanorama() = default;

bool PhStereoPanorama::prepare(const Setting &setting,
                               const PhColor &clearColor) {
  if (setting.faceSize <= 0 || !passes().prepare())
    return false;
  _impl->setting = setting;
  const int steps = (std::clamp(setting.views, FewestViews, MostViews) + 3) / 4;
  if (steps != _impl->steps) {
    _impl->steps = steps;
    _impl->plan = ringsOf(steps);
  }
  _impl->rings = _impl->plan;
  // As fine as a face of a cube is in its middle, or as fine as there is room
  // for.
  float scale = 0.5f * static_cast<float>(setting.faceSize);
  PhVector2i size = lay(_impl->rings, scale);
  while (std::max(size.x(), size.y()) > static_cast<int>(kLargestTexture)) {
    scale *= 0.9f;
    size = lay(_impl->rings, scale);
  }
  // As wide as it is in whole pixels, so that these are square.
  for (Ring &ring : _impl->rings) {
    const float wide = 0.5f * (static_cast<float>(ring.width) / scale -
                               ring.right + ring.left);
    const float tall = 0.5f * (static_cast<float>(ring.height) / scale -
                               ring.top + ring.bottom);
    ring.left -= wide;
    ring.right += wide;
    ring.bottom -= tall;
    ring.top += tall;
  }
  return _impl->ensure(size, clearColor);
}

std::vector<PhStereoPanorama::View> PhStereoPanorama::views(bool right) const {
  const Setting &setting = _impl->setting;
  const float side = (right ? 0.5f : -0.5f) * setting.eyeDistance;
  PhProjection3d straight;
  straight.setPerspective(90.0f, 1.0f, setting.nearPlane, setting.farPlane);

  std::vector<View> views;
  for (const Ring &ring : _impl->rings) {
    PhMatrix4f projection = straight.matrix();
    projection(0, 0) = 2.0f / (ring.right - ring.left);
    projection(0, 2) = (ring.right + ring.left) / (ring.right - ring.left);
    projection(1, 1) = 2.0f / (ring.top - ring.bottom);
    projection(1, 2) = (ring.top + ring.bottom) / (ring.top - ring.bottom);
    for (int i = 0; i < ring.count; ++i) {
      const float turn =
          2.0f * kPi * static_cast<float>(i) / static_cast<float>(ring.count);
      const PhVector3f beside = besideOf(turn);
      const PhVector3f ahead = towards(turn);
      const PhVector3f straightUp(0.0f, 1.0f, 0.0f);
      View view;
      view.position = setting.position + beside * (side * ring.share);
      view.forward =
          ahead * std::cos(ring.tilt) + straightUp * std::sin(ring.tilt);
      const PhVector3f up =
          straightUp * std::cos(ring.tilt) - ahead * std::sin(ring.tilt);
      const std::array<PhVector3f, 3> rows{beside, up, -view.forward};
      PhMatrix4f seen = PhMatrix4f::Identity();
      for (int r = 0; r < 3; ++r) {
        seen(r, 0) = rows[r].x();
        seen(r, 1) = rows[r].y();
        seen(r, 2) = rows[r].z();
        seen(r, 3) = -rows[r].dot(view.position);
      }
      view.viewProjection = projection * seen;
      view.tile = {ring.x + (i % ring.perRow) * ring.width,
                   ring.y + (i / ring.perRow) * ring.height, ring.width,
                   ring.height};
      views.push_back(view);
    }
  }
  return views;
}

PhGpuTexture *PhStereoPanorama::texture() const { return _impl->color.get(); }
PhGpuTexture *PhStereoPanorama::depth() const { return _impl->depth.get(); }

bool PhStereoPanorama::composite(PhGpuCommandBuffer &commands,
                                 PhGpuTexture &target,
                                 PhEnvironmentLayout layout,
                                 const PhColor &background, bool right) const {
  if (!_impl->color || !_impl->depth)
    return false;
  const Setting &setting = _impl->setting;
  Block block;
  block.params[0] = static_cast<float>(static_cast<int>(layout));
  block.params[1] = static_cast<float>(_impl->steps);
  block.params[2] = (right ? 0.5f : -0.5f) * setting.eyeDistance;
  block.params[3] = setting.convergenceDistance;
  block.heights[0] = kApartTo;
  block.heights[1] = kTogetherFrom;
  const float range = setting.farPlane - setting.nearPlane;
  block.heights[2] = setting.farPlane / range;
  block.heights[3] = setting.farPlane * setting.nearPlane / range;
  // Linear and premultiplied, as everything in a scene target is.
  block.clearColor[0] = std::pow(background.r, 2.2f) * background.a;
  block.clearColor[1] = std::pow(background.g, 2.2f) * background.a;
  block.clearColor[2] = std::pow(background.b, 2.2f) * background.a;
  block.clearColor[3] = background.a;
  for (size_t i = 0; i < _impl->rings.size(); ++i) {
    const Ring &ring = _impl->rings[i];
    RingBlock &into = block.rings[i];
    into.look[0] = ring.share;
    into.look[1] = std::sin(ring.tilt);
    into.look[2] = std::cos(ring.tilt);
    into.look[3] = static_cast<float>(ring.count);
    into.frame[0] = ring.left;
    into.frame[1] = ring.bottom;
    into.frame[2] = 1.0f / (ring.right - ring.left);
    into.frame[3] = 1.0f / (ring.top - ring.bottom);
    into.tile[0] = static_cast<float>(ring.x);
    into.tile[1] = static_cast<float>(ring.y);
    into.tile[2] = static_cast<float>(ring.width);
    into.tile[3] = static_cast<float>(ring.height);
    into.row[0] = static_cast<float>(ring.perRow);
  }
  return passes().draw(
      commands, 0, {_impl->color.get(), _impl->depth.get()}, {&target},
      static_cast<int>(target.width()), static_cast<int>(target.height()),
      PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
}
