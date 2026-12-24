#ifdef __APPLE__

#include "core/PhLog.hpp"
#include "input/PhGlobalInput.hpp"
#include "input/PhInputServer.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <array>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/hidsystem/IOLLEvent.h>

namespace {

// How often what is held is compared with what the system says is held.
constexpr CFTimeInterval kCheckSeconds = 0.25;
constexpr CFTimeInterval kNever = 1.0e10;

// The last virtual key code there is.
constexpr size_t kMacKeyCount = 128;

// A key that changes the flags rather than being typed. Its event says only
// that they changed.
struct Modifier {
  PhKey key;
  CGEventFlags kind; // either of the two
  CGEventFlags own, other;
};
constexpr Modifier kModifiers[] = {
    {PhKey::ControlLeft, kCGEventFlagMaskControl, NX_DEVICELCTLKEYMASK,
     NX_DEVICERCTLKEYMASK},
    {PhKey::ControlRight, kCGEventFlagMaskControl, NX_DEVICERCTLKEYMASK,
     NX_DEVICELCTLKEYMASK},
    {PhKey::ShiftLeft, kCGEventFlagMaskShift, NX_DEVICELSHIFTKEYMASK,
     NX_DEVICERSHIFTKEYMASK},
    {PhKey::ShiftRight, kCGEventFlagMaskShift, NX_DEVICERSHIFTKEYMASK,
     NX_DEVICELSHIFTKEYMASK},
    {PhKey::AltLeft, kCGEventFlagMaskAlternate, NX_DEVICELALTKEYMASK,
     NX_DEVICERALTKEYMASK},
    {PhKey::AltRight, kCGEventFlagMaskAlternate, NX_DEVICERALTKEYMASK,
     NX_DEVICELALTKEYMASK},
    {PhKey::MetaLeft, kCGEventFlagMaskCommand, NX_DEVICELCMDKEYMASK,
     NX_DEVICERCMDKEYMASK},
    {PhKey::MetaRight, kCGEventFlagMaskCommand, NX_DEVICERCMDKEYMASK,
     NX_DEVICELCMDKEYMASK},
};

bool isDown(const Modifier &modifier, CGEventFlags flags) {
  if (flags & modifier.own)
    return true;
  // What a program made up may not say which of the two it is.
  return (flags & modifier.kind) && !(flags & modifier.other);
}

// Whether the system has it down: the hardware's events are in the one table,
// those a program sent past it in the other.
template <typename Ask> bool heldInSystem(Ask ask) {
  return ask(kCGEventSourceStateHIDSystemState) ||
         ask(kCGEventSourceStateCombinedSessionState);
}

// A listen-only event tap: a copy of every event of the session, whichever
// application is in front. Nothing waits for it, and it can hold nothing back.
//
// What comes through has the devices already merged into one keyboard and one
// pointer, so none is named. A password field that asks for it (secure input)
// and the lock screen keep their keys to themselves.
class PhEventTapGlobalInput final : public PhGlobalInput {
public:
  explicit PhEventTapGlobalInput(PhInputServer &server) : _server(server) {}
  ~PhEventTapGlobalInput() override { stop(); }

  bool start(std::string &whyNot) override {
    // Opens the system's question the first time, and lists the application in
    // the settings.
    if (!CGPreflightListenEventAccess() && !CGRequestListenEventAccess()) {
      whyNot = "macOS does not let this application read input yet: allow it "
               "in System Settings, Privacy & Security, Input Monitoring, and "
               "start it again";
      return false;
    }
    std::promise<std::string> ready;
    std::future<std::string> failure = ready.get_future();
    _thread = std::jthread(
        [this, ready = std::move(ready)]() mutable { run(std::move(ready)); });
    whyNot = failure.get();
    if (whyNot.empty())
      return true;
    _thread.join();
    return false;
  }

  void stop() override {
    if (!_thread.joinable())
      return;
    // Performed by the loop itself: a stop sent before it runs would be lost.
    CFRunLoopRef loop = _loop;
    CFRunLoopPerformBlock(loop, kCFRunLoopDefaultMode, ^{
      CFRunLoopStop(loop);
    });
    CFRunLoopWakeUp(loop);
    _thread.join();
    CFRelease(_loop);
    _loop = nullptr;
  }

  std::vector<std::string> deviceNames() const override { return {}; }

  void setGrabbed(std::vector<std::string> names) override {
    if (names == _grabbed)
      return;
    _grabbed = std::move(names);
    if (!_grabbed.empty())
      PH_LOG_WARN("Global input: on macOS no device can be taken away from "
                  "other programs; the devices to grab are only observed");
  }

private:
  // ── The thread ───────────────────────────────────────────────────────────

  void run(std::promise<std::string> ready) {
    PhThread::setCurrentThreadName("PhGlobalInput");
    CGEventMask kinds = 0;
    for (const CGEventType type :
         {kCGEventKeyDown, kCGEventKeyUp, kCGEventFlagsChanged,
          kCGEventMouseMoved, kCGEventLeftMouseDragged,
          kCGEventRightMouseDragged, kCGEventOtherMouseDragged,
          kCGEventLeftMouseDown, kCGEventLeftMouseUp, kCGEventRightMouseDown,
          kCGEventRightMouseUp, kCGEventOtherMouseDown, kCGEventOtherMouseUp,
          kCGEventScrollWheel})
      kinds |= CGEventMaskBit(type);
    _tap = CGEventTapCreate(kCGSessionEventTap, kCGTailAppendEventTap,
                            kCGEventTapOptionListenOnly, kinds,
                            &PhEventTapGlobalInput::onEvent, this);
    if (!_tap) {
      ready.set_value("macOS refused to let input be read (Input Monitoring in "
                      "System Settings, Privacy & Security)");
      return;
    }
    _loop = CFRunLoopGetCurrent();
    CFRetain(_loop);
    CFRunLoopSourceRef events = CFMachPortCreateRunLoopSource(nullptr, _tap, 0);
    CFRunLoopAddSource(_loop, events, kCFRunLoopDefaultMode);
    CFRunLoopTimerContext self{0, this, nullptr, nullptr, nullptr};
    _check = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + kNever,
                                  kNever, 0, 0, &PhEventTapGlobalInput::onCheck,
                                  &self);
    CFRunLoopAddTimer(_loop, _check, kCFRunLoopDefaultMode);
    _at.reset();
    ready.set_value({});

    CFRunLoopRun();

    CFRunLoopTimerInvalidate(_check);
    CFRelease(_check);
    CFMachPortInvalidate(_tap);
    CFRelease(events);
    CFRelease(_tap);
    letGo([](size_t) { return false; }, [](unsigned) { return false; });
  }

  static CGEventRef onEvent(CGEventTapProxy, CGEventType type, CGEventRef event,
                            void *self) {
    static_cast<PhEventTapGlobalInput *>(self)->read(type, event);
    return event; // of no consequence to a tap that only listens
  }

  static void onCheck(CFRunLoopTimerRef, void *self) {
    static_cast<PhEventTapGlobalInput *>(self)->check();
  }

  // ── What is held ─────────────────────────────────────────────────────────

  // Lets go of what is not held any more.
  template <typename KeyHeld, typename ButtonHeld>
  void letGo(KeyHeld keyHeld, ButtonHeld buttonHeld) {
    for (size_t code = 0; code < kMacKeyCount; ++code)
      if (_keysDown[code] && !keyHeld(code)) {
        _keysDown[code] = false;
        submit(phKeyFromMacKeyCode(static_cast<uint32_t>(code)),
               PhKeyRecord::Action::Release);
      }
    for (unsigned b = 0; b < 8; ++b)
      if ((_buttonsDown & (1u << b)) && !buttonHeld(b)) {
        _buttonsDown = static_cast<uint8_t>(_buttonsDown & ~(1u << b));
        PhPointerRecord record;
        record.kind = PhPointerRecord::Kind::Release;
        record.button = static_cast<PhMouseButton>(b);
        _server.submitPointer(PhInputScope::System, record);
      }
  }

  // A release is not heard when the machine is locked by the very keys it is
  // of, when a password field has the keyboard, or while the tap was off. The
  // system knows of it all the same.
  void check() {
    letGo(
        [](size_t code) {
          return heldInSystem([&](CGEventSourceStateID state) {
            return CGEventSourceKeyState(state, static_cast<CGKeyCode>(code));
          });
        },
        [](unsigned button) {
          // PhMouseButton counts as the system does.
          return heldInSystem([&](CGEventSourceStateID state) {
            return CGEventSourceButtonState(state,
                                            static_cast<CGMouseButton>(button));
          });
        });
    checkSoon();
  }

  void checkSoon() {
    const bool held = _buttonsDown != 0 ||
                      std::ranges::find(_keysDown, true) != _keysDown.end();
    CFRunLoopTimerSetNextFireDate(_check, CFAbsoluteTimeGetCurrent() +
                                              (held ? kCheckSeconds : kNever));
  }

  // ── Input ────────────────────────────────────────────────────────────────

  void read(CGEventType type, CGEventRef event) {
    switch (type) {
    case kCGEventKeyDown:
    case kCGEventKeyUp:
      handleKey(event, type == kCGEventKeyDown);
      break;
    case kCGEventFlagsChanged:
      handleModifier(event);
      break;
    case kCGEventMouseMoved:
    case kCGEventLeftMouseDragged:
    case kCGEventRightMouseDragged:
    case kCGEventOtherMouseDragged:
      move(event);
      break;
    case kCGEventLeftMouseDown:
    case kCGEventRightMouseDown:
    case kCGEventOtherMouseDown:
      button(event, true);
      break;
    case kCGEventLeftMouseUp:
    case kCGEventRightMouseUp:
    case kCGEventOtherMouseUp:
      button(event, false);
      break;
    case kCGEventScrollWheel:
      wheel(event);
      break;
    case kCGEventTapDisabledByTimeout:
    case kCGEventTapDisabledByUserInput:
      // Turned off for being slow (a machine that slept, a debugger), or
      // because it is not allowed any more.
      if (CGPreflightListenEventAccess())
        CGEventTapEnable(_tap, true);
      else
        PH_LOG_WARN("Global input: macOS does not let input be read any more");
      check();
      break;
    default:
      break;
    }
  }

  void submit(PhKey key, PhKeyRecord::Action action) {
    _server.submitKey(PhInputScope::System, key, action);
  }

  static size_t codeOf(CGEventRef event) {
    return static_cast<size_t>(
        CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
  }

  void handleKey(CGEventRef event, bool down) {
    const size_t code = codeOf(event);
    const PhKey key = phKeyFromMacKeyCode(static_cast<uint32_t>(code));
    if (key == PhKey::None || code >= kMacKeyCount)
      return;
    PhKeyRecord::Action action = PhKeyRecord::Action::Release;
    if (down)
      action = _keysDown[code] || CGEventGetIntegerValueField(
                                      event, kCGKeyboardEventAutorepeat)
                   ? PhKeyRecord::Action::Repeat
                   : PhKeyRecord::Action::Press;
    _keysDown[code] = down;
    submit(key, action);
    checkSoon();
  }

  void handleModifier(CGEventRef event) {
    const size_t code = codeOf(event);
    const PhKey key = phKeyFromMacKeyCode(static_cast<uint32_t>(code));
    if (key == PhKey::CapsLock) {
      // Told once each time it is pressed: that the lock went on, or off.
      submit(key, PhKeyRecord::Action::Press);
      submit(key, PhKeyRecord::Action::Release);
      return;
    }
    const auto *modifier = std::ranges::find(kModifiers, key, &Modifier::key);
    if (modifier == std::end(kModifiers) || code >= kMacKeyCount)
      return;
    const bool down = isDown(*modifier, CGEventGetFlags(event));
    if (down == _keysDown[code])
      return;
    _keysDown[code] = down;
    submit(key,
           down ? PhKeyRecord::Action::Press : PhKeyRecord::Action::Release);
    checkSoon();
  }

  // Where the pointer is: in points from the top left of the main screen, as
  // Qt has it.
  static void place(PhPointerRecord &record, CGPoint at) {
    record.hasPosition = true;
    record.x = static_cast<float>(at.x);
    record.y = static_cast<float>(at.y);
  }

  void move(CGEventRef event) {
    const auto field = [&](CGEventField which) {
      return static_cast<float>(CGEventGetDoubleValueField(event, which));
    };
    const CGPoint at = CGEventGetLocation(event);
    PhPointerRecord record;
    record.kind = PhPointerRecord::Kind::Move;
    // As the device measured it, before the system's acceleration.
    record.dx = field(kCGEventUnacceleratedPointerMovementX);
    record.dy = field(kCGEventUnacceleratedPointerMovementY);
    if (record.dx == 0.0f && record.dy == 0.0f) {
      record.dx = field(kCGMouseEventDeltaX);
      record.dy = field(kCGMouseEventDeltaY);
    }
    // One that says where rather than how far (a remote desktop, a program).
    if (record.dx == 0.0f && record.dy == 0.0f && _at) {
      record.dx = static_cast<float>(at.x - _at->x);
      record.dy = static_cast<float>(at.y - _at->y);
    }
    const bool moved = !_at || !CGPointEqualToPoint(*_at, at);
    _at = at;
    if (!moved && record.dx == 0.0f && record.dy == 0.0f)
      return;
    place(record, at);
    _server.submitPointer(PhInputScope::System, record);
  }

  void button(CGEventRef event, bool down) {
    // Which is the main one is a setting, applied by now. The system counts
    // left, right, middle, back, forward.
    const int64_t number =
        CGEventGetIntegerValueField(event, kCGMouseEventButtonNumber);
    if (number < 0 || number > static_cast<int64_t>(PhMouseButton::Forward))
      return;
    const unsigned bit = 1u << static_cast<unsigned>(number);
    _buttonsDown =
        static_cast<uint8_t>(down ? _buttonsDown | bit : _buttonsDown & ~bit);
    PhPointerRecord record;
    record.kind =
        down ? PhPointerRecord::Kind::Press : PhPointerRecord::Kind::Release;
    record.button = static_cast<PhMouseButton>(number);
    place(record, CGEventGetLocation(event));
    _server.submitPointer(PhInputScope::System, record);
    checkSoon();
  }

  void wheel(CGEventRef event) {
    // In notches, as Qt counts them, so that System is what Application would
    // be: a wheel's step is one however fast it is turned, and 60 points of a
    // trackpad are as much. The horizontal one counts to the left here.
    const auto notches = [&](CGEventField lines, CGEventField points) {
      if (CGEventGetIntegerValueField(event, kCGScrollWheelEventIsContinuous))
        return static_cast<float>(CGEventGetDoubleValueField(event, points)) /
               60.0f;
      const double turned = CGEventGetDoubleValueField(event, lines);
      return turned > 0.0 ? 1.0f : turned < 0.0 ? -1.0f : 0.0f;
    };
    PhPointerRecord record;
    record.kind = PhPointerRecord::Kind::Wheel;
    record.dy = notches(kCGScrollWheelEventFixedPtDeltaAxis1,
                        kCGScrollWheelEventPointDeltaAxis1);
    record.dx = -notches(kCGScrollWheelEventFixedPtDeltaAxis2,
                         kCGScrollWheelEventPointDeltaAxis2);
    if (record.dx != 0.0f || record.dy != 0.0f)
      _server.submitPointer(PhInputScope::System, record);
  }

  PhInputServer &_server;
  std::vector<std::string> _grabbed;
  CFRunLoopRef _loop = nullptr; // set before start() returns
  // The thread's.
  CFMachPortRef _tap = nullptr;
  CFRunLoopTimerRef _check = nullptr;
  std::array<bool, kMacKeyCount> _keysDown{}; // by the system's code
  uint8_t _buttonsDown = 0;
  std::optional<CGPoint> _at;
  std::jthread _thread;
};

} // namespace

std::unique_ptr<PhGlobalInput>
phCreateEventTapGlobalInput(PhInputServer &server) {
  return std::make_unique<PhEventTapGlobalInput>(server);
}

#endif
