#include "scene/2d/PhScene2dRenderer.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {
std::unique_ptr<PhGpuTexture> newTarget(PhGpuDevice &device, int width,
                                        int height, PhGpuSampleCount samples) {
  auto texture = device.newTexture();
  if (!texture)
    return nullptr;
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::ColorTarget);
  texture->setSize(width, height);
  texture->setMipLevels(1);
  texture->setSampleCount(samples);
  if (!texture->create())
    return nullptr;
  return texture;
}

// The finest lines are never closer than this on screen.
constexpr float kGridMinSpacingPx = 8.0f;
constexpr float kGridAlpha = 0.28f;
const PhColor kGridColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kAxisXColor{0.86f, 0.32f, 0.32f, 0.85f};
const PhColor kAxisYColor{0.42f, 0.74f, 0.30f, 0.85f};
constexpr float kAxisWidthPx = 1.5f;
constexpr float kAxisEdgeWidthPx = 3.0f;
constexpr float kAxisEdgeAlpha = 0.85f;

// How strongly a decade of lines `spacingPx` apart shows: nothing at the
// finest spacing, full two decades later. A line belongs to every decade it
// is a multiple of and takes the strongest, so as a zoom passes a decade the
// finest lines fade in from nothing and nothing jumps.
float gridStrength(float spacingPx) {
  const float t =
      std::clamp(std::log10(spacingPx / kGridMinSpacingPx) * 0.5f, 0.0f, 1.0f);
  return std::sqrt(t);
}

// Lines every power of ten of world units across the view -- the world
// rectangle `view` (y up), `scale` pixels to a unit -- and the two axes
// through the origin, in world space.
void addGrid(PhPrimitiveBatch &batch, const PhRectf &view, float scale) {
  if (!(scale > 0.0f) || view.isEmpty())
    return;
  const PhVector2f min = view.min();
  const PhVector2f max = view.max();
  const double step = std::pow(
      10.0,
      std::ceil(std::log10(kGridMinSpacingPx / static_cast<double>(scale))));
  const float spacing = static_cast<float>(step) * scale;
  const float strength[3] = {gridStrength(spacing),
                             gridStrength(spacing * 10.0f),
                             gridStrength(spacing * 100.0f)};

  auto lineColor = [&](int64_t index) {
    const int decade = index % 100 == 0 ? 2 : index % 10 == 0 ? 1 : 0;
    PhColor c = kGridColor;
    c.a = kGridAlpha * strength[decade];
    return c;
  };
  auto across = [&](float lo, float hi, auto &&add) {
    const int64_t first = static_cast<int64_t>(std::floor(lo / step));
    const int64_t last = static_cast<int64_t>(std::ceil(hi / step));
    for (int64_t i = first; i <= last; ++i) {
      if (i == 0)
        continue; // the axis
      const PhColor c = lineColor(i);
      if (c.a > 0.004f)
        add(static_cast<float>(static_cast<double>(i) * step), c);
    }
  };
  across(min.x(), max.x(), [&](float x, const PhColor &c) {
    batch.addLine({x, min.y(), 0.0f}, {x, max.y(), 0.0f}, 1.0f, c);
  });
  across(min.y(), max.y(), [&](float y, const PhColor &c) {
    batch.addLine({min.x(), y, 0.0f}, {max.x(), y, 0.0f}, 1.0f, c);
  });
  // An axis out of view stays on the edge it left by, thicker and dimmer, so
  // the way back to the origin is always on screen.
  const float edge = kAxisEdgeWidthPx * 0.5f / scale;
  auto axis = [&](float at, float lo, float hi, const PhColor &color,
                  auto &&add) {
    if (at >= lo && at <= hi) {
      add(at, kAxisWidthPx, color);
      return;
    }
    PhColor dim = color;
    dim.a *= kAxisEdgeAlpha;
    add(at < lo ? lo + edge : hi - edge, kAxisEdgeWidthPx, dim);
  };
  axis(0.0f, min.y(), max.y(), kAxisXColor,
       [&](float y, float w, const PhColor &c) {
         batch.addLine({min.x(), y, 0.0f}, {max.x(), y, 0.0f}, w, c);
       });
  axis(0.0f, min.x(), max.x(), kAxisYColor,
       [&](float x, float w, const PhColor &c) {
         batch.addLine({x, min.y(), 0.0f}, {x, max.y(), 0.0f}, w, c);
       });
}
} // namespace

struct PhScene2dRenderer::Impl {
  std::unique_ptr<PhGpuTexture> renderTarget;
  std::unique_ptr<PhGpuTexture> msaaTarget; // null when MSAA is off
  PhGpuSampleCount samples = PhGpuSampleCount::Count1;
  PhImage cpuImage;
  int width = 0;
  int height = 0;
  float pixelRatio = 1.0f;
  PhColor clearColor = editorBackground();
  bool pipelinedReadback = false;
  PhGpuTexture *sharedTarget = nullptr;
  PhPrimitiveBatch gizmos;
  // Its own batch: a batch's buffers hold one flush per pass.
  PhPrimitiveBatch grid;

  // What the editor's overlays are drawn for: the world rectangle in view, how
  // many of the view's pixels make a unit there, and how many it has.
  struct Overlays {
    PhRectf view;
    float pixelsPerUnit = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
  };

  // One pass: clear, the scene, then (with overlays) its gizmos; then the
  // picture leaves by the shared texture or a read-back.
  bool render(PhScene2d &scene, const PhMatrix4f &viewProjection,
              const PhColor &clear, const Overlays *overlays,
              std::span<PhNode2d *const> selected) {
    const bool editor = overlays != nullptr;
    if (!renderTarget || !renderTarget->isValid() || !cpuImage.isValid())
      return false;
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    auto cb = gs->device()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;

    PhGpuColorTargetInfo color;
    if (msaaTarget) {
      color.texture = msaaTarget.get();
      color.resolveTexture = renderTarget.get();
    } else {
      color.texture = renderTarget.get();
    }
    color.clearColor = clear;
    color.clear = true;
    color.store = true;
    if (!cb->beginRenderPass(&color, 1, nullptr))
      return false;
    cb->setViewport(
        {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)});
    cb->setScissor({0, 0, width, height});

    // The editor's grid lies under everything the scene draws.
    if (editor) {
      grid.setDepthFormat(PhGpuTextureFormat::Unknown);
      grid.setSampleCount(samples);
      grid.clear();
      addGrid(grid, overlays->view, overlays->pixelsPerUnit);
      grid.flush(*cb, viewProjection, overlays->width, overlays->height);
    }

    scene.draw(*cb, viewProjection, PhGpuTextureFormat::RGBA8, samples, editor);

    if (editor) {
      gizmos.setDepthFormat(PhGpuTextureFormat::Unknown);
      gizmos.setSampleCount(samples);
      gizmos.clear();
      scene.drawGizmos(gizmos, viewProjection, 1.0f / overlays->pixelsPerUnit,
                       selected);
      gizmos.flush(*cb, viewProjection, overlays->width, overlays->height);
    }
    cb->endRenderPass();

    if (sharedTarget)
      return sharedTarget->copyFrom(*cb, *renderTarget);
    return renderTarget->download(*cb, cpuImage.data(), pipelinedReadback);
  }
};

PhScene2dRenderer::PhScene2dRenderer() : _impl(std::make_unique<Impl>()) {}
PhScene2dRenderer::~PhScene2dRenderer() = default;

void PhScene2dRenderer::setSize(int width, int height, float pixelRatio) {
  _impl->pixelRatio = pixelRatio > 0.0f ? pixelRatio : 1.0f;
  if (_impl->width == width && _impl->height == height && _impl->renderTarget)
    return;
  _impl->renderTarget.reset();
  _impl->msaaTarget.reset();
  _impl->cpuImage.clear();
  _impl->width = 0;
  _impl->height = 0;
  if (width <= 0 || height <= 0)
    return;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;
  auto target =
      newTarget(*gs->device(), width, height, PhGpuSampleCount::Count1);
  if (!target)
    return;
  const PhGpuSampleCount samples = gs->msaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (samples != PhGpuSampleCount::Count1) {
    msaa = newTarget(*gs->device(), width, height, samples);
    if (!msaa)
      return;
  }
  _impl->renderTarget = std::move(target);
  _impl->msaaTarget = std::move(msaa);
  _impl->samples = samples;
  _impl->cpuImage.resize(width, height, PhImage::Format::RGBA8);
  _impl->width = width;
  _impl->height = height;
}

int PhScene2dRenderer::width() const { return _impl->width; }
int PhScene2dRenderer::height() const { return _impl->height; }

bool PhScene2dRenderer::isReady() const {
  return _impl->renderTarget && _impl->renderTarget->isValid() &&
         _impl->cpuImage.isValid();
}

PhColor PhScene2dRenderer::editorBackground() {
  return {0.165f, 0.168f, 0.176f, 1.0f};
}

void PhScene2dRenderer::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

void PhScene2dRenderer::setPipelinedReadback(bool on) {
  _impl->pipelinedReadback = on;
}

bool PhScene2dRenderer::collectReadback() {
  return _impl->renderTarget && _impl->renderTarget->collectPendingDownload();
}

bool PhScene2dRenderer::readbackSkipped() const {
  return _impl->renderTarget && _impl->renderTarget->lastDownloadSkipped();
}

bool PhScene2dRenderer::hasPendingReadback() const {
  return _impl->renderTarget && _impl->renderTarget->hasPendingDownload();
}

void PhScene2dRenderer::setSharedTarget(PhGpuTexture *target) {
  _impl->sharedTarget = target;
}

bool PhScene2dRenderer::render(PhScene2d &scene, PhCameraComponent2d &camera) {
  return _impl->render(scene, camera.viewProjectionMatrix(),
                       camera.backgroundColor(), nullptr, {});
}

bool PhScene2dRenderer::renderEditor(PhScene2d &scene,
                                     std::span<PhNode2d *const> selected) {
  const auto ofView = [&](int pixels) {
    return static_cast<int>(
        std::lround(static_cast<float>(pixels) / _impl->pixelRatio));
  };
  scene.setViewportSize(ofView(_impl->width), ofView(_impl->height));
  const auto width = static_cast<float>(scene.viewportWidth());
  const auto height = static_cast<float>(scene.viewportHeight());
  const PhVector2f min = scene.viewportToWorld(0.0f, height);
  const PhVector2f max = scene.viewportToWorld(width, 0.0f);
  const Impl::Overlays overlays{PhRectf(min, max - min), scene.viewScale(),
                                width, height};
  return _impl->render(scene, scene.editorViewProjection(), _impl->clearColor,
                       &overlays, selected);
}

bool PhScene2dRenderer::renderRegion(PhScene2d &scene, const PhRectf &region,
                                     bool overlays) {
  if (region.isEmpty() || _impl->width <= 0)
    return false;
  // The same projection as the editor's view (editorViewProjection), of this
  // rectangle rather than of the view.
  const PhVector2f center = region.center();
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  viewProjection(0, 0) = 2.0f / region.width();
  viewProjection(1, 1) = 2.0f / region.height();
  viewProjection(2, 2) = 0.0f;
  viewProjection(0, 3) = -2.0f * center.x() / region.width();
  viewProjection(1, 3) = -2.0f * center.y() / region.height();
  const auto width = static_cast<float>(_impl->width);
  const Impl::Overlays drawn{region, width / region.width(), width,
                             static_cast<float>(_impl->height)};
  return _impl->render(scene, viewProjection, _impl->clearColor,
                       overlays ? &drawn : nullptr, {});
}

const PhImage *PhScene2dRenderer::image() const {
  return _impl->cpuImage.isValid() ? &_impl->cpuImage : nullptr;
}
