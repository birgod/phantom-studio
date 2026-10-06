#include "PhDisplayClock.hpp"
#include "PhFrameStamp.hpp"
#include "PhThread.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

#if defined(_WIN32)
// clang-format off: windows.h goes first
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
// clang-format on
#elif defined(__linux__)
#include "PhDrmVBlank.hpp"
#include <string>
#elif defined(__APPLE__)
#include <CoreGraphics/CoreGraphics.h>
#include <CoreVideo/CoreVideo.h>
#include <mach/mach_time.h>
#include <vector>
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

  // Last: destroyed first, so whatever reports the blanks stops before what it
  // writes goes. A thread of ours; on macOS a display link, whose thread is
  // Core Video's.
  std::jthread watcher;
  std::shared_ptr<void> link;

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
PhDisplayClock::~PhDisplayClock() = default;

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
#elif defined(__APPLE__)
namespace {

// The display a window is on, as Quartz numbers it. SDL keeps the number to
// itself, but says where the display is on the desktop, which it has from
// Quartz unchanged: the display is the one exactly there. None when nothing
// is, or more than one -- which mirrored displays are not, since only the one
// the others repeat is active, and it is the one SDL knows too.
CGDirectDisplayID quartzDisplayOf(SDL_Window *window) {
  SDL_Rect bounds{};
  const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
  if (!display || !SDL_GetDisplayBounds(display, &bounds))
    return kCGNullDirectDisplay;

  uint32_t count = 0;
  if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess)
    return kCGNullDirectDisplay;
  std::vector<CGDirectDisplayID> displays(count);
  if (CGGetActiveDisplayList(count, displays.data(), &count) != kCGErrorSuccess)
    return kCGNullDirectDisplay;
  displays.resize(std::min<size_t>(count, displays.size()));

  CGDirectDisplayID found = kCGNullDirectDisplay;
  for (CGDirectDisplayID candidate : displays) {
    const CGRect place = CGDisplayBounds(candidate);
    if (static_cast<int>(place.origin.x) != bounds.x ||
        static_cast<int>(place.origin.y) != bounds.y ||
        static_cast<int>(place.size.width) != bounds.w ||
        static_cast<int>(place.size.height) != bounds.h)
      continue;
    if (found != kCGNullDirectDisplay)
      return kCGNullDirectDisplay;
    found = candidate;
  }
  return found;
}

// macOS has no call that waits for a blank. It has display links, which call
// back once a refresh on a thread of their own and say when the picture being
// asked for goes up -- and that is a blank: measured against what a Metal
// layer reports of its presents, to the microsecond.
//
// ⚠️ Deprecated since macOS 15 for the links a view, a window or a screen
// makes. Those are AppKit's and want a run loop to call back on; this one is
// plain C, takes a display by its number, and is still what they are made of.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
class DisplayLink {
public:
  // Null when the display has none to give.
  static std::shared_ptr<DisplayLink> start(CGDirectDisplayID display,
                                            PhDisplayClock &clock) {
    CVDisplayLinkRef link = nullptr;
    if (CVDisplayLinkCreateWithCGDisplay(display, &link) != kCVReturnSuccess ||
        !link)
      return nullptr;
    std::shared_ptr<DisplayLink> started(new DisplayLink(link, clock));
    if (CVDisplayLinkSetOutputCallback(link, &DisplayLink::refreshed,
                                       started.get()) != kCVReturnSuccess ||
        CVDisplayLinkStart(link) != kCVReturnSuccess)
      return nullptr;
    return started;
  }

  ~DisplayLink() {
    // Returns once a call in flight has: nothing reaches the clock after.
    CVDisplayLinkStop(_link);
    CVDisplayLinkRelease(_link);
  }

  DisplayLink(const DisplayLink &) = delete;
  DisplayLink &operator=(const DisplayLink &) = delete;

private:
  DisplayLink(CVDisplayLinkRef link, PhDisplayClock &clock)
      : _link(link), _clock(clock) {
    mach_timebase_info(&_timebase);
  }

  static CVReturn refreshed(CVDisplayLinkRef, const CVTimeStamp *,
                            const CVTimeStamp *outputTime, CVOptionFlags,
                            CVOptionFlags *, void *context) {
    if (!(outputTime->flags & kCVTimeStampHostTimeValid))
      return kCVReturnSuccess;
    auto *self = static_cast<DisplayLink *>(context);
    // The blank is a refresh or two ahead, on the display's own count: how
    // late this call is does not enter into it, and the call itself comes up
    // to a millisecond either side of where it should. It is given in the
    // host's ticks, which stop while the computer sleeps where the steady
    // clock goes on -- so it is carried over as how far ahead of now it is.
    const auto ahead =
        static_cast<int64_t>(outputTime->hostTime - mach_absolute_time());
    self->_clock.blanked(PhFrameStamp::now() +
                         ahead * self->_timebase.numer / self->_timebase.denom);
    return kCVReturnSuccess;
  }

  CVDisplayLinkRef _link;
  PhDisplayClock &_clock;
  mach_timebase_info_data_t _timebase{};
};
#pragma clang diagnostic pop

} // namespace

std::shared_ptr<PhDisplayClock> PhDisplayClock::forWindow(void *sdlWindow) {
  auto *window = static_cast<SDL_Window *>(sdlWindow);
  if (!window)
    return nullptr;
  // None when the display cannot be told from another: the clock of another
  // one would be worse than none.
  const CGDirectDisplayID display = quartzDisplayOf(window);
  if (display == kCGNullDirectDisplay)
    return nullptr;

  auto &registry = clockRegistry<CGDirectDisplayID>();
  std::lock_guard lock(registry.mutex);
  auto &known = registry.clocks[display];
  if (auto existing = known.lock())
    return existing;

  std::shared_ptr<PhDisplayClock> clock(new PhDisplayClock);
  clock->_impl->link = DisplayLink::start(display, *clock);
  if (!clock->_impl->link)
    return nullptr;
  known = clock;
  return clock;
}
#else
std::shared_ptr<PhDisplayClock> PhDisplayClock::forWindow(void *) {
  return nullptr;
}
#endif
