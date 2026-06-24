#include "PhCompositeWindow.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhWindow.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>

namespace {
// Watched by an SDL event filter (runs on the event-pumping thread) to flag a
// close request for one window without owning the event loop.
struct CloseWatch {
  SDL_WindowID windowId = 0;
  std::atomic<bool> requested{false};
};

bool eventWatch(void *userdata, SDL_Event *event) {
  auto *watch = static_cast<CloseWatch *>(userdata);
  if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
      event->window.windowID == watch->windowId)
    watch->requested.store(true, std::memory_order_relaxed);
  return true; // keep the event in the queue
}

// Aspect-fit a source rect of aspect sw:sh into the cell [cellX,cellY,cellW,
// cellH] of the swapchain, letterboxing inside the cell.
void blitLayer(PhGpuCommandBuffer &cb, PhGpuTexture &src, PhGpuTexture &dst,
               int sx, int sy, int sw, int sh, int cellX, int cellY, int cellW,
               int cellH, bool clearDst) {
  if (sw <= 0 || sh <= 0 || cellW <= 0 || cellH <= 0)
    return;
  const float srcAspect = static_cast<float>(sw) / static_cast<float>(sh);
  const float cellAspect =
      static_cast<float>(cellW) / static_cast<float>(cellH);
  int w = cellW, h = cellH;
  if (srcAspect > cellAspect)
    h = static_cast<int>(static_cast<float>(cellW) / srcAspect);
  else
    w = static_cast<int>(static_cast<float>(cellH) * srcAspect);
  const int x = cellX + (cellW - w) / 2;
  const int y = cellY + (cellH - h) / 2;
  cb.blitTexture(src, dst, x, y, w, h, PhColor{0.0f, 0.0f, 0.0f, 1.0f}, sx, sy,
                 sw, sh, clearDst);
}
} // namespace

struct PhCompositeWindow::Impl {
  int width = 1280;
  int height = 720;
  std::string title;
  uint32_t displayId = 0;
  bool fullscreen = false;

  PhWindow window;
  bool claimed = false;
  CloseWatch watch;
};

PhCompositeWindow::PhCompositeWindow(int width, int height,
                                     const std::string &title)
    : _impl(std::make_unique<Impl>()) {
  _impl->width = width > 0 ? width : 1280;
  _impl->height = height > 0 ? height : 720;
  _impl->title = title.empty() ? "Phantom Output" : title;
}

PhCompositeWindow::~PhCompositeWindow() { close(); }

void PhCompositeWindow::setTargetDisplay(uint32_t displayId) {
  _impl->displayId = displayId;
}

void PhCompositeWindow::setFullscreen(bool fullscreen) {
  _impl->fullscreen = fullscreen;
}

bool PhCompositeWindow::open() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  _impl->window.create(_impl->width, _impl->height, _impl->title, false);
  if (!_impl->window.isValid())
    return false;
  _impl->watch.windowId =
      SDL_GetWindowID(static_cast<SDL_Window *>(_impl->window.nativeWindow()));

  if (_impl->displayId != 0)
    _impl->window.moveToDisplay(_impl->displayId);
  if (_impl->fullscreen)
    _impl->window.setFullscreen(true);

  auto *device = gs->getDevice();
  if (!device->claimWindow(_impl->window.nativeWindow())) {
    _impl->window.destroy();
    return false;
  }
  _impl->claimed = true;

  // Decouple this output's present from the display refresh so its vsync
  // cadence doesn't beat against the scene render rate (periodic hitches).
  // Mailbox (tear-free triple buffer) preferred; fall back to Immediate, else
  // vsync.
  if (!device->setSwapchainPresentMode(_impl->window.nativeWindow(),
                                       PhGpuDevice::PresentMode::Mailbox))
    device->setSwapchainPresentMode(_impl->window.nativeWindow(),
                                    PhGpuDevice::PresentMode::Immediate);
  SDL_AddEventWatch(eventWatch, &_impl->watch);
  return true;
}

void PhCompositeWindow::close() {
  if (!_impl)
    return;
  SDL_RemoveEventWatch(eventWatch, &_impl->watch);
  if (_impl->claimed) {
    if (auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
        gs && gs->getDevice())
      gs->getDevice()->releaseWindow(_impl->window.nativeWindow());
    _impl->claimed = false;
  }
  _impl->window.destroy();
}

bool PhCompositeWindow::closeRequested() const {
  return _impl->watch.requested.load(std::memory_order_relaxed);
}

void PhCompositeWindow::present(const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->claimed)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto cb = gs->getDevice()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;

  PhGpuTexture swapchain;
  uint32_t sw = 0, sh = 0;
  if (!cb->acquireSwapchainTexture(_impl->window.nativeWindow(), swapchain, sw,
                                   sh, /*wait=*/false))
    return; // nothing to present this frame (e.g. minimized)

  bool first = true;
  for (const auto &l : layers) {
    if (!l.texture || !l.texture->isValid())
      continue;
    const int tw = static_cast<int>(l.texture->width());
    const int th = static_cast<int>(l.texture->height());

    // Normalized crop -> source pixel rect.
    int sx = static_cast<int>(l.srcX * tw), sy = static_cast<int>(l.srcY * th);
    int cw = static_cast<int>(l.srcW * tw), ch = static_cast<int>(l.srcH * th);
    if (cw <= 0) {
      sx = 0;
      cw = tw;
    }
    if (ch <= 0) {
      sy = 0;
      ch = th;
    }

    // Normalized placement -> destination pixel cell in the swapchain.
    int cellX = static_cast<int>(l.dstX * sw);
    int cellY = static_cast<int>(l.dstY * sh);
    int cellW = static_cast<int>(l.dstW * sw);
    int cellH = static_cast<int>(l.dstH * sh);
    if (cellW <= 0)
      cellW = static_cast<int>(sw) - cellX;
    if (cellH <= 0)
      cellH = static_cast<int>(sh) - cellY;

    // The first drawn layer clears the whole window (background); later layers
    // preserve it and composite on top.
    blitLayer(*cb, *l.texture, swapchain, sx, sy, cw, ch, cellX, cellY, cellW,
              cellH, /*clearDst=*/first);
    first = false;
  }

  cb->submit(/*waitForIdle=*/false); // presents without stalling the device
}
