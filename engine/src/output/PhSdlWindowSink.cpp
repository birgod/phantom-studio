#include "PhSdlWindowSink.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhWindow.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <memory>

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

// Aspect-fit a src texture (sw×sh) into the dst swapchain (dw×dh), letterboxing
// the remainder, and record the blit on the command buffer.
void blitFit(PhGpuCommandBuffer &cb, PhGpuTexture &src, PhGpuTexture &dst,
             int srcW, int srcH, uint32_t dstW, uint32_t dstH) {
  if (srcW <= 0 || srcH <= 0 || dstW == 0 || dstH == 0)
    return;
  const float srcAspect = static_cast<float>(srcW) / static_cast<float>(srcH);
  const float dstAspect = static_cast<float>(dstW) / static_cast<float>(dstH);
  int w = static_cast<int>(dstW), h = static_cast<int>(dstH);
  if (srcAspect > dstAspect)
    h = static_cast<int>(static_cast<float>(dstW) / srcAspect);
  else
    w = static_cast<int>(static_cast<float>(dstH) * srcAspect);
  const int x = (static_cast<int>(dstW) - w) / 2;
  const int y = (static_cast<int>(dstH) - h) / 2;
  cb.blitTexture(src, dst, x, y, w, h, PhColor{0.0f, 0.0f, 0.0f, 1.0f});
}
} // namespace

struct PhSdlWindowSink::Impl {
  int width = 1280;
  int height = 720;
  std::string title;
  uint32_t displayId = 0;
  bool fullscreen = false;

  PhWindow window;
  bool claimed = false;
  CloseWatch watch;

  // Frame upload texture (Sampler), recreated when the frame size changes.
  std::unique_ptr<PhGpuTexture> uploadTexture;
  int uploadWidth = 0;
  int uploadHeight = 0;
};

PhSdlWindowSink::PhSdlWindowSink(int width, int height,
                                 const std::string &title)
    : _impl(std::make_unique<Impl>()) {
  _impl->width = width > 0 ? width : 1280;
  _impl->height = height > 0 ? height : 720;
  _impl->title = title.empty() ? "Phantom Output" : title;
}

PhSdlWindowSink::~PhSdlWindowSink() { close(); }

void PhSdlWindowSink::setTargetDisplay(uint32_t displayId) {
  _impl->displayId = displayId;
}

void PhSdlWindowSink::setFullscreen(bool fullscreen) {
  _impl->fullscreen = fullscreen;
}

bool PhSdlWindowSink::open() {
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

  // Decouple this output's present from the display refresh: with the default
  // vsync, the present cadence beats against the scene render rate and causes
  // periodic frame hitches. Mailbox (tear-free triple buffer) is preferred;
  // fall back to Immediate, else leave vsync.
  if (!device->setSwapchainPresentMode(_impl->window.nativeWindow(),
                                       PhGpuDevice::PresentMode::Mailbox))
    device->setSwapchainPresentMode(_impl->window.nativeWindow(),
                                    PhGpuDevice::PresentMode::Immediate);
  SDL_AddEventWatch(eventWatch, &_impl->watch);
  return true;
}

void PhSdlWindowSink::close() {
  if (!_impl)
    return;
  SDL_RemoveEventWatch(eventWatch, &_impl->watch);
  _impl->uploadTexture.reset();
  if (_impl->claimed) {
    if (auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
        gs && gs->getDevice())
      gs->getDevice()->releaseWindow(_impl->window.nativeWindow());
    _impl->claimed = false;
  }
  _impl->window.destroy();
}

bool PhSdlWindowSink::closeRequested() const {
  return _impl->watch.requested.load(std::memory_order_relaxed);
}

std::string PhSdlWindowSink::describe() const {
  std::string mode = _impl->fullscreen ? "Fullscreen" : "Window";
  if (_impl->displayId != 0)
    mode += " (display " + std::to_string(_impl->displayId) + ")";
  return mode;
}

void PhSdlWindowSink::presentCpu(const PhImage &frame) {
  if (!_impl->claimed || !frame.isValid())
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();

  const int fw = frame.width(), fh = frame.height();

  // (Re)create the upload texture when the frame size changes.
  if (!_impl->uploadTexture || _impl->uploadWidth != fw ||
      _impl->uploadHeight != fh) {
    auto tex = device->newTexture();
    tex->setType(PhGpuTextureType::Texture2D);
    tex->setFormat(PhGpuTextureFormat::RGBA8);
    tex->setUsage(PhGpuTextureUsage::Sampler);
    tex->setSize(static_cast<uint32_t>(fw), static_cast<uint32_t>(fh));
    tex->setMipLevels(1);
    if (!tex->create())
      return;
    _impl->uploadTexture = std::move(tex);
    _impl->uploadWidth = fw;
    _impl->uploadHeight = fh;
  }

  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;

  // cycle: a new frame may be uploaded while the previous present is still in
  // flight (submit below does not wait for idle).
  _impl->uploadTexture->uploadFromImage(*cb, frame, /*cycle=*/true);

  PhGpuTexture swapchain;
  uint32_t sw = 0, sh = 0;
  if (!cb->acquireSwapchainTexture(_impl->window.nativeWindow(), swapchain, sw,
                                   sh, /*wait=*/false)) {
    cb->submit(/*waitForIdle=*/false); // flush the upload; nothing to present
    return;
  }

  blitFit(*cb, *_impl->uploadTexture, swapchain, fw, fh, sw, sh);
  cb->submit(/*waitForIdle=*/false); // presents without stalling the device
}

void PhSdlWindowSink::presentGpu(PhGpuTexture &texture) {
  if (!_impl->claimed || !texture.isValid())
    return;
  blitToSwapchain(texture);
}

void PhSdlWindowSink::blitToSwapchain(PhGpuTexture &texture) {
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

  blitFit(*cb, texture, swapchain, static_cast<int>(texture.width()),
          static_cast<int>(texture.height()), sw, sh);
  cb->submit(/*waitForIdle=*/false); // presents without stalling the device
}
