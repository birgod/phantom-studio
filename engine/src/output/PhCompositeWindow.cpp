#include "output/PhCompositeWindow.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "os/PhDisplay.hpp"
#include "os/PhWindow.hpp"
#include "output/PhDisplayClock.hpp"
#include "render/PhOutputCompositor.hpp"

#include <atomic>
#include <mutex>

#include <SDL3/SDL.h>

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

// The output windows open now, for setKeepAbove, and how they sit. Main thread
// only, like opening and closing them.
std::vector<PhWindow *> g_openWindows;
bool g_keepAbove = true;

// Whether an exported application has a window on the desktop, not filling a
// screen: that one is worked in like any other program's.
bool g_onDesktop = false;

void applyCursor() {
  if (g_keepAbove && !g_onDesktop)
    SDL_HideCursor();
  else
    SDL_ShowCursor();
}

// Whether the screen (0 = the primary one) shows HDR, by its own word where
// the platform gives one; otherwise assumed, and the swapchain decides.
bool screenShowsHdr(uint32_t displayId) {
  for (const PhDisplayInfo &display : PhDisplay::list())
    if (displayId ? display.id == displayId : display.primary)
      return display.hdr.value_or(true);
  return true;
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
  // Keeps present() (output worker) and close() (main thread) apart: the
  // window must not be released from under a frame being presented into it.
  // Never held while waiting on anything but the GPU lock.
  std::mutex presentMutex;
  // Whether the last present() reached the swapchain (see
  // PhOutputTarget::lastPresentDelivered). Written and read on the presenting
  // thread.
  bool delivered = true;
  // The refresh of the display the window was put on. Set on the main thread
  // in open() and close(), read from the worker: hence the lock.
  mutable std::mutex clockMutex;
  std::shared_ptr<PhDisplayClock> clock;
  // What the swapchain carries, settled in open(): SDR, or PQ on an HDR10 one.
  PhColorSpace signal;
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

void PhCompositeWindow::setKeepAbove(bool keepAbove) {
  if (g_keepAbove == keepAbove)
    return;
  g_keepAbove = keepAbove;
  for (PhWindow *window : g_openWindows)
    window->setAlwaysOnTop(keepAbove);
  // Before the first output there is no window to show a pointer over; open()
  // sets it as it should be then.
  if (!g_openWindows.empty())
    applyCursor();
}

bool PhCompositeWindow::keepAbove() { return g_keepAbove; }

// Presented from the output worker, not the GUI thread. The editor's thread
// stalls for tens of milliseconds at a time -- a panel rebuilding on
// selection, a 4K editor window presenting -- and every frame due in that time
// was dropped from the projector. The window is still created, claimed,
// released and destroyed on the main thread (open / close); only acquiring the
// swapchain image and presenting move, which Direct3D 12, Vulkan and Metal all
// allow off the window's thread even though SDL documents the conservative
// rule. What the move does require is that the main thread never waits on a
// present in progress -- DXGI can message the window's thread from inside one
// -- which is why the server presents this without its own lock held.
PhOutputTargetCaps PhCompositeWindow::caps() const {
  PhOutputTargetCaps caps;
  caps.requiresMainThread = false;
  caps.selfSynchronized = true;
  return caps;
}

std::string PhCompositeWindow::describe() const {
  std::string desc = _impl->fullscreen ? "Fullscreen" : "Window";
  if (_impl->displayId != 0)
    desc += " (display " + std::to_string(_impl->displayId) + ")";
  return desc;
}

bool PhCompositeWindow::open() {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  // A utility window: an output is part of the editor, not an application of
  // its own, so it gets no taskbar button and no place in the window switcher.
  // Unless it is what an application of its own shows, and goes by its name.
  // Hidden until it is where it belongs (see below).
  const std::string &application = PhEngine::instance().config().application;
  _impl->window.create(_impl->width, _impl->height,
                       application.empty() ? _impl->title : application,
                       /*hidden=*/true, /*utility=*/application.empty());
  if (!_impl->window.isValid())
    return false;
  _impl->watch.windowId =
      SDL_GetWindowID(static_cast<SDL_Window *>(_impl->window.nativeWindow()));

  // An output is watched, not worked in: it stays above the editor whichever
  // window has focus, and a pointer crossing it never ends up in the picture.
  // SDL's cursor is shown only over SDL's own windows -- the editor's are Qt's
  // and set their own -- and outputs are the only SDL windows, so hiding it
  // process-wide hides it over outputs alone. It is left hidden on close, since
  // another output may still be open. Unless the editor is to be worked on top
  // of them (setKeepAbove).
  const bool onDesktop = !application.empty() && !_impl->fullscreen;
  g_onDesktop = g_onDesktop || onDesktop;
  _impl->window.setAlwaysOnTop(g_keepAbove && !onDesktop);
  applyCursor();

  // Placement and fullscreen in one step: doing them separately restores an
  // output onto the primary screen instead of the one it was put on.
  _impl->window.placeOnDisplay(_impl->displayId, _impl->fullscreen);
  // Shown only now: created visible, it appeared wherever the desktop first
  // put it -- an empty window over the editor -- before moving to its screen.
  _impl->window.show();
  SDL_SyncWindow(static_cast<SDL_Window *>(_impl->window.nativeWindow()));
  {
    // After placing it: the clock is the display's, not the window's.
    std::lock_guard clockLock(_impl->clockMutex);
    _impl->clock = PhDisplayClock::forWindow(_impl->window.nativeWindow());
  }

  auto *device = gs->device();
  if (!device->claimWindow(_impl->window.nativeWindow())) {
    _impl->window.destroy();
    return false;
  }
  _impl->claimed = true;

  // Decouple this output's present from the display refresh so its vsync
  // cadence doesn't beat against the scene render rate (periodic hitches).
  // Mailbox (tear-free triple buffer) preferred; fall back to Immediate, else
  // vsync.
  //
  // HDR is an HDR10 swapchain on a screen showing HDR. A display takes PQ, so
  // an HLG output is shown as PQ here: the same light, which is what the
  // screen is for. Anywhere else the window shows SDR.
  //
  // The screen's own word comes first: Windows offers an HDR10 swapchain on a
  // screen whose HDR is off as well, and shows it as SDR -- reference white
  // above SDR's white, so the picture is blown out.
  void *native = _impl->window.nativeWindow();
  _impl->signal = {};
  if (outputColor() != PhOutputColor::Sdr) {
    using Color = PhGpuDevice::SwapchainColor;
    using Mode = PhGpuDevice::PresentMode;
    if (!screenShowsHdr(_impl->displayId))
      PH_LOG_WARN("PhCompositeWindow: HDR is off for display {} in the "
                  "display settings -- '{}' shows SDR",
                  _impl->displayId, _impl->title);
    else if (device->setSwapchainParameters(native, Color::Hdr10,
                                            Mode::Mailbox) ||
             device->setSwapchainParameters(native, Color::Hdr10,
                                            Mode::Immediate) ||
             device->setSwapchainParameters(native, Color::Hdr10, Mode::Vsync))
      _impl->signal = phOutputColorSpace(PhOutputColor::Pq);
    else
      PH_LOG_WARN("PhCompositeWindow: display {} takes no HDR10 swapchain "
                  "-- '{}' shows SDR",
                  _impl->displayId, _impl->title);
  }
  if (!_impl->signal.isHdr() && !device->setSwapchainPresentMode(
                                    native, PhGpuDevice::PresentMode::Mailbox))
    device->setSwapchainPresentMode(native,
                                    PhGpuDevice::PresentMode::Immediate);
  setSignalColor(_impl->signal);
  SDL_AddEventWatch(eventWatch, &_impl->watch);
  g_openWindows.push_back(&_impl->window);
  return true;
}

void PhCompositeWindow::close() {
  if (!_impl)
    return;
  // Waits out a present in progress; one that starts after this sees the
  // window unclaimed and does nothing.
  std::lock_guard presentLock(_impl->presentMutex);
  std::erase(g_openWindows, &_impl->window);
  SDL_RemoveEventWatch(eventWatch, &_impl->watch);
  {
    std::lock_guard clockLock(_impl->clockMutex);
    _impl->clock.reset();
  }
  // Off the screen before anything is taken from it. Without its swapchain a
  // window shows its bare background, and destroying a fullscreen one first
  // brings it back to its windowed size: both were on screen for a moment, as
  // a blank screen and then a blank rectangle.
  _impl->window.hide();
  if (_impl->claimed) {
    if (auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
        gs && gs->device())
      gs->device()->releaseWindow(_impl->window.nativeWindow());
    _impl->claimed = false;
  }
  _impl->window.destroy();
}

uint32_t PhCompositeWindow::windowId() const { return _impl->watch.windowId; }

bool PhCompositeWindow::closeRequested() const {
  return _impl->watch.requested.load(std::memory_order_relaxed);
}

void PhCompositeWindow::present(PhOutputCompositor &compositor,
                                const std::vector<PhOutputFeed> &layers) {
  std::lock_guard presentLock(_impl->presentMutex);
  // Not delivered until it is: every way out below short of the submit leaves
  // the frame for the server to offer again.
  _impl->delivered = false;
  if (!_impl->claimed)
    return;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;
  auto *device = gs->device();
  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;

  PhGpuTexture swapchain;
  uint32_t sw = 0, sh = 0;
  if (!cb->acquireSwapchainTexture(_impl->window.nativeWindow(), swapchain, sw,
                                   sh, /*wait=*/false))
    return; // no image free this instant (or minimized): try again shortly

  // ⚠️ Record and submit under the GPU render lock. The layers are canvas
  // masters a runtime renders on its own thread with cycle=true, and SDL swaps
  // a cycled texture's backing when the pass is *recorded*, not submitted. A
  // read recorded in between binds the new backing and, submitted first, runs
  // before anything is written to it: one frame of an older picture or of
  // uninitialized memory -- a flash that appears only now and then. The
  // swapchain acquire stays outside: that is the part that can wait on the
  // display, and holding the lock across it queues the scene behind vsync.
  std::lock_guard lock(PhGpuServer::renderMutex());
  if (!compositor.render(*cb, swapchain, layers,
                         PhColor(0.0f, 0.0f, 0.0f, 1.0f), _impl->signal))
    return;

  cb->submit(/*waitForIdle=*/false); // presents without stalling the device
  _impl->delivered = true;
}

bool PhCompositeWindow::lastPresentDelivered() const {
  return _impl->delivered;
}

std::shared_ptr<PhDisplayClock> PhCompositeWindow::displayClock() const {
  std::lock_guard clockLock(_impl->clockMutex);
  return _impl->clock;
}
