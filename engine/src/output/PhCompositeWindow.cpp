#include "PhCompositeWindow.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhLayerCompositor.hpp"
#include "PhWindow.hpp"
#include <SDL3/SDL.h>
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

PhCompositeWindow::PhCompositeWindow(const std::string &title, uint32_t display,
                                     bool fullscreen, int width, int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->width = width > 0 ? width : 1280;
  _impl->height = height > 0 ? height : 720;
  _impl->title = title.empty() ? "Phantom Output" : title;
  _impl->displayId = display;
  _impl->fullscreen = fullscreen;
}

PhCompositeWindow::~PhCompositeWindow() { close(); }

std::string PhCompositeWindow::describe() const {
  std::string desc = _impl->fullscreen ? "Fullscreen" : "Window";
  if (_impl->displayId != 0)
    desc += " (display " + std::to_string(_impl->displayId) + ")";
  return desc;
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

  // An output is watched, not worked in: it stays above the editor whichever
  // window has focus, and a pointer crossing it never ends up in the picture.
  // SDL's cursor is shown only over SDL's own windows -- the editor's are Qt's
  // and set their own -- and outputs are the only SDL windows, so hiding it
  // process-wide hides it over outputs alone. It is left hidden on close, since
  // another output may still be open.
  _impl->window.setAlwaysOnTop(true);
  SDL_HideCursor();

  // Placement and fullscreen in one step: doing them separately restores an
  // output onto the primary screen instead of the one it was put on.
  _impl->window.placeOnDisplay(_impl->displayId, _impl->fullscreen);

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

void PhCompositeWindow::present(PhLayerCompositor &compositor,
                                const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->claimed)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();
  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;

  PhGpuTexture swapchain;
  uint32_t sw = 0, sh = 0;
  if (!cb->acquireSwapchainTexture(_impl->window.nativeWindow(), swapchain, sw,
                                   sh, /*wait=*/false))
    return; // nothing to present this frame (e.g. minimized)

  // ⚠️ Record and submit under the GPU render lock. The layers are canvas
  // masters a runtime renders on its own thread with cycle=true, and SDL swaps
  // a cycled texture's backing when the pass is *recorded*, not submitted. A
  // read recorded in between binds the new backing and, submitted first, runs
  // before anything is written to it: one frame of an older picture or of
  // uninitialized memory -- a flash that appears only now and then. The
  // swapchain acquire stays outside: that is the part that can wait on the
  // display, and holding the lock across it queues the scene behind vsync.
  std::lock_guard lock(PhGpuServer::renderMutex());
  if (!compositor.render(*cb, swapchain, layers))
    return;

  cb->submit(/*waitForIdle=*/false); // presents without stalling the device
}
