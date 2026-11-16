#include "output/PhDisplayClock.hpp"

#include "core/PhFrameStamp.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>

#include <SDL3/SDL.h>

#if defined(_WIN32)
// clang-format off: windows.h goes first
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
// clang-format on
#elif defined(__linux__)
#include "output/PhDrmVBlank.hpp"

#include <string>
#elif defined(__APPLE__) && defined(__OBJC__)
// Display links are AppKit's, which is spoken in Objective-C: on macOS this
// file is compiled as Objective-C++, with reference counting left to the
// compiler (see the engine's CMakeLists).
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#endif

namespace {
// Blanks seen in one unbroken rhythm before the clock is believed: half a
// second at 60Hz, enough for the period to be averaged to well under a tenth of
// a millisecond.
constexpr int kBlanksToLock = 30;
// How far one blank moves the clock's idea of where blanks fall. Small: the
// watcher wakes a little late by a varying amount, and the blank itself does
// not move.
constexpr double kPhaseGain = 0.1;
// How far one present moves the step phase toward mid-refresh.
constexpr double kStepPhaseGain = 0.05;

// One clock per display, for as long as anything holds it. Immortal, like the
// other registries reached from threads that can outlive static destruction.
template <typename Display> struct ClockRegistry {
  std::mutex mutex;
  std::map<Display, std::weak_ptr<PhDisplayClock>> clocks;
};
template <typename Display> ClockRegistry<Display> &clockRegistry() {
  static auto *registry = new ClockRegistry<Display>;
  return *registry;
}
} // namespace

struct PhDisplayClock::Impl {
  mutable std::mutex mutex;
  // The rhythm being measured: its first blank, how many refreshes since, and
  // the last one seen.
  int64_t runStartNs = 0;
  int64_t runBlanks = 0;
  int64_t lastSeenNs = 0;
  // Of the run's blanks, how many came one refresh after the one before and
  // how many after a gap; and how many in a row since have fit no rhythm.
  int64_t singles = 0;
  int64_t gaps = 0;
  int offRhythm = 0;
  // The filtered result: a blank, and the period averaged over the run.
  double anchorNs = 0.0;
  double periodNs = 0.0;
  // Where steps paced by this clock begin, past a blank.
  double stepPhaseNs = 0.0;

  // Last: destroyed first, so the watcher stops before what it writes goes.
  std::jthread watcher;

  void restart(int64_t timeNs) {
    runStartNs = timeNs;
    runBlanks = 0;
    singles = 0;
    gaps = 0;
    offRhythm = 0;
    anchorNs = static_cast<double>(timeNs);
    periodNs = 0.0;
  }

  // ⚠️ Mostly one refresh apart, too: a period half the display's own also
  // fits every blank -- each one two of its periods after the last -- and a
  // clock that started from a stray mid-refresh return locked onto 120Hz on
  // a 60Hz display, and put every frame between two blanks.
  bool lockedLocked() const {
    return periodNs > 0.0 && runBlanks >= kBlanksToLock && singles > gaps;
  }

  double nextBlankLocked(int64_t timeNs) const {
    const double n =
        std::floor((static_cast<double>(timeNs) - anchorNs) / periodNs) + 1.0;
    return anchorNs + n * periodNs;
  }
};

PhDisplayClock::PhDisplayClock() : _impl(std::make_unique<Impl>()) {}
PhDisplayClock::~PhDisplayClock() {
  // ⚠️ Here, not left to the members going: the watcher calls blanked() until
  // it has stopped, and a unique_ptr may be emptied before what it held is
  // destroyed (libc++'s is). A blank arriving in between found no Impl.
  if (_impl->watcher.joinable()) {
    _impl->watcher.request_stop();
    _impl->watcher.join();
  }
}

std::shared_ptr<PhDisplayClock> PhDisplayClock::manual() {
  return std::shared_ptr<PhDisplayClock>(new PhDisplayClock);
}

void PhDisplayClock::blanked(int64_t timeNs) {
  auto &d = *_impl;
  std::lock_guard lock(d.mutex);
  if (d.lastSeenNs == 0) {
    d.lastSeenNs = timeNs;
    d.restart(timeNs);
    return;
  }
  const int64_t sinceLast = timeNs - d.lastSeenNs;
  if (d.periodNs <= 0.0) {
    d.lastSeenNs = timeNs;
    // The second blank of a run: the first guess at the period. Anything
    // outside 10Hz..500Hz is not a refresh.
    if (sinceLast > 2'000'000 && sinceLast < 100'000'000) {
      d.periodNs = static_cast<double>(sinceLast);
      d.runBlanks = 1;
      d.anchorNs = static_cast<double>(timeNs);
    } else {
      d.restart(timeNs);
    }
    return;
  }
  // A blank or two can go unseen -- the watcher was not scheduled in time --
  // and the rhythm still holds. One off the rhythm is passed over: the wait
  // can return between blanks now and then. Several in a row are a new
  // rhythm: the display changed mode, or slept.
  const double refreshes =
      std::round(static_cast<double>(sinceLast) / d.periodNs);
  if (refreshes < 1.0 || refreshes > 8.0 ||
      std::abs(static_cast<double>(sinceLast) - refreshes * d.periodNs) >
          d.periodNs / 4.0) {
    if (++d.offRhythm >= 3) {
      d.lastSeenNs = timeNs;
      d.restart(timeNs);
    }
    return;
  }
  d.offRhythm = 0;
  d.lastSeenNs = timeNs;
  // A run whose blanks keep arriving two periods apart has the period wrong
  // by half: start over from what the blanks are actually doing.
  (refreshes == 1.0 ? d.singles : d.gaps) += 1;
  if (d.gaps >= kBlanksToLock && d.gaps > d.singles * 4) {
    d.restart(timeNs);
    return;
  }
  d.runBlanks += static_cast<int64_t>(refreshes);
  // The period over the whole run: each blank's timing error divided by the
  // number of refreshes, so it settles to the display's own rate.
  d.periodNs = static_cast<double>(timeNs - d.runStartNs) /
               static_cast<double>(d.runBlanks);
  const double predicted = d.anchorNs + refreshes * d.periodNs;
  d.anchorNs =
      predicted + (static_cast<double>(timeNs) - predicted) * kPhaseGain;
}

bool PhDisplayClock::locked() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lockedLocked();
}

int64_t PhDisplayClock::periodNs() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int64_t>(_impl->periodNs);
}

double PhDisplayClock::refreshHz() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->periodNs > 0.0 ? 1e9 / _impl->periodNs : 0.0;
}

int64_t PhDisplayClock::nextBlank(int64_t timeNs) const {
  std::lock_guard lock(_impl->mutex);
  if (_impl->periodNs <= 0.0)
    return timeNs;
  return static_cast<int64_t>(_impl->nextBlankLocked(timeNs));
}

int64_t PhDisplayClock::nextStep(int64_t previousNs, int64_t nowNs,
                                 int refreshes) const {
  std::lock_guard lock(_impl->mutex);
  const auto &d = *_impl;
  if (d.periodNs <= 0.0)
    return nowNs;
  const double period = d.periodNs;
  const double step = period * std::max(refreshes, 1);
  const double earliest =
      std::max(static_cast<double>(previousNs) + step - period / 2.0,
               static_cast<double>(nowNs) - period / 2.0);
  const double first = d.anchorNs + d.stepPhaseNs;
  const double n = std::ceil((earliest - first) / period);
  return static_cast<int64_t>(first + n * period);
}

int64_t PhDisplayClock::stepPhaseNs() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int64_t>(_impl->stepPhaseNs);
}

void PhDisplayClock::presented(int64_t timeNs) {
  auto &d = *_impl;
  std::lock_guard lock(d.mutex);
  if (!d.lockedLocked())
    return;
  // Ahead of the next blank by more than half a refresh: the steps can begin
  // later. By less: earlier. The fixed point is the middle.
  const double margin = d.nextBlankLocked(timeNs) - static_cast<double>(timeNs);
  d.stepPhaseNs += (margin - d.periodNs / 2.0) * kStepPhaseGain;
  d.stepPhaseNs = std::fmod(d.stepPhaseNs, d.periodNs);
  if (d.stepPhaseNs < 0.0)
    d.stepPhaseNs += d.periodNs;
}

#if defined(_WIN32)
namespace {
using Microsoft::WRL::ComPtr;

// The DXGI output showing `monitor`, on whichever adapter drives it.
ComPtr<IDXGIOutput> outputFor(HMONITOR monitor) {
  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    return nullptr;
  ComPtr<IDXGIAdapter1> adapter;
  for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND;
       ++a) {
    ComPtr<IDXGIOutput> output;
    for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND;
         ++o) {
      DXGI_OUTPUT_DESC desc{};
      if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == monitor)
        return output;
    }
  }
  return nullptr;
}
} // namespace

std::shared_ptr<PhDisplayClock> PhDisplayClock::forWindow(void *sdlWindow) {
  auto *window = static_cast<SDL_Window *>(sdlWindow);
  if (!window)
    return nullptr;
  auto hwnd = static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                             SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  if (!hwnd)
    return nullptr;
  HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);

  auto &registry = clockRegistry<HMONITOR>();
  std::lock_guard lock(registry.mutex);
  if (auto existing = registry.clocks[monitor].lock())
    return existing;
  ComPtr<IDXGIOutput> output = outputFor(monitor);
  if (!output)
    return nullptr;

  std::shared_ptr<PhDisplayClock> clock(new PhDisplayClock);
  clock->_impl->watcher =
      std::jthread([raw = clock.get(), output](std::stop_token stop) {
        PhThread::setCurrentThreadName("Display clock");
        // Late by however long it takes to be scheduled after the blank: the
        // less, the less there is to filter out.
        PhThread::setCurrentThreadPriority(PhThread::Priority::High);
        while (!stop.stop_requested()) {
          // Returns at the blank; fails while the display is off or gone.
          if (FAILED(output->WaitForVBlank())) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
          }
          raw->blanked(PhFrameStamp::now());
        }
      });
  registry.clocks[monitor] = clock;
  return clock;
}
#elif defined(__linux__)
std::shared_ptr<PhDisplayClock> PhDisplayClock::forWindow(void *sdlWindow) {
  // Null when the display cannot be told from the others the kernel drives:
  // the clock of another one would be worse than none (see PhDrmVBlank).
  const auto output = PhDrmVBlank::outputForWindow(sdlWindow);
  if (!output)
    return nullptr;

  auto &registry = clockRegistry<std::string>();
  std::lock_guard lock(registry.mutex);
  auto &known = registry.clocks[output->card + "/" + output->connector];
  if (auto existing = known.lock())
    return existing;
  std::shared_ptr<PhDrmVBlank> blanks = PhDrmVBlank::open(*output);
  if (!blanks)
    return nullptr;

  std::shared_ptr<PhDisplayClock> clock(new PhDisplayClock);
  clock->_impl->watcher =
      std::jthread([raw = clock.get(), blanks](std::stop_token stop) {
        PhThread::setCurrentThreadName("Display clock");
        // The kernel says when the blank was, so waking late for it costs
        // nothing in itself -- but a blank not read before the next is one
        // the clock never sees.
        PhThread::setCurrentThreadPriority(PhThread::Priority::High);
        while (!stop.stop_requested()) {
          // Gives up every so often to see whether it should stop; comes
          // back with nothing while the display is off or gone.
          if (const int64_t blankNs = blanks->wait(100))
            raw->blanked(blankNs);
        }
      });
  known = clock;
  return clock;
}
#elif defined(__APPLE__) && defined(__OBJC__)
// macOS has no call that waits for a blank. A screen gives a display link
// instead, which calls this once a refresh on the run loop it is put on.
@interface PhDisplayLinkTarget : NSObject
- (instancetype)initWithClock:(PhDisplayClock *)clock;
- (void)refreshed:(CADisplayLink *)link;
@end

@implementation PhDisplayLinkTarget {
  // Not kept alive from here: the clock owns the thread the link runs on, and
  // stops it before it goes.
  PhDisplayClock *_clock;
}

- (instancetype)initWithClock:(PhDisplayClock *)clock {
  if ((self = [super init]))
    _clock = clock;
  return self;
}

- (void)refreshed:(CADisplayLink *)link {
  // When the picture being asked for goes up, which is a blank: measured
  // against what a Metal layer reports of its presents, to the microsecond.
  // It is on the display's own count, so how late this call comes does not
  // enter into it. Given in the host's time, which stops while the computer
  // sleeps where the steady clock goes on -- so it is carried over as how far
  // ahead of now it is.
  const double ahead = link.targetTimestamp - CACurrentMediaTime();
  _clock->blanked(PhFrameStamp::now() + static_cast<int64_t>(ahead * 1e9));
}
@end

namespace {

// The thread `screen`'s display link calls `clock` on, running until it is
// asked to stop. Not running at all when the screen has no link to give.
std::jthread watchScreen(NSScreen *screen, PhDisplayClock &clock) {
  PhDisplayLinkTarget *target =
      [[PhDisplayLinkTarget alloc] initWithClock:&clock];
  CADisplayLink *link =
      [screen displayLinkWithTarget:target selector:@selector(refreshed:)];
  if (!link)
    return {};
  return std::jthread([link](std::stop_token stop) {
    PhThread::setCurrentThreadName("Display clock");
    // The link says when the blank is, so being called late for it costs
    // nothing in itself -- but a refresh this thread is not there for is one
    // the clock never sees.
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);
    @autoreleasepool {
      // A link calls on the run loop of the thread it is added from: this
      // one's, which nothing else holds up.
      [link addToRunLoop:NSRunLoop.currentRunLoop forMode:NSDefaultRunLoopMode];
      // Asked to stop, the run loop is told to return rather than left to
      // find out: whoever closes an output waits for this thread.
      const CFRunLoopRef runLoop = CFRunLoopGetCurrent();
      const std::stop_callback wake(stop,
                                    [runLoop] { CFRunLoopStop(runLoop); });
      while (!stop.stop_requested()) {
        @autoreleasepool {
          // Gives up every so often all the same, should it have been told
          // before it was running. Comes back at once when the link has gone
          // from the run loop, which is not to be spun on.
          if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false) ==
              kCFRunLoopRunFinished)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
      }
      [link invalidate];
    }
  });
}

} // namespace

std::shared_ptr<PhDisplayClock> PhDisplayClock::forWindow(void *sdlWindow) {
  auto *window = static_cast<SDL_Window *>(sdlWindow);
  if (!window)
    return nullptr;
  @autoreleasepool {
    // The screen the window is on, as AppKit has it, and the number Quartz
    // knows that display by. No screen for a window that is on none.
    auto *cocoaWindow = (__bridge NSWindow *)SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,
        nullptr);
    NSScreen *screen = cocoaWindow.screen;
    NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
    if (!number)
      return nullptr;

    auto &registry = clockRegistry<CGDirectDisplayID>();
    std::lock_guard lock(registry.mutex);
    auto &known = registry.clocks[number.unsignedIntValue];
    if (auto existing = known.lock())
      return existing;

    std::shared_ptr<PhDisplayClock> clock(new PhDisplayClock);
    clock->_impl->watcher = watchScreen(screen, *clock);
    if (!clock->_impl->watcher.joinable())
      return nullptr;
    known = clock;
    return clock;
  }
}
#else
std::shared_ptr<PhDisplayClock> PhDisplayClock::forWindow(void *) {
  return nullptr;
}
#endif
