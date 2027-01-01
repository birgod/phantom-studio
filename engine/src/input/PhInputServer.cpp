#include "input/PhInputServer.hpp"

#include "PhEngine.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "input/PhGlobalInput.hpp"
#include "output/PhOutputServer.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <deque>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>

#include <SDL3/SDL.h>

namespace {

constexpr size_t kKeyHistory = 1024;
constexpr size_t kPointerHistory = 2048;
constexpr size_t kScopeCount = 3;

// Virtual pads are numbered apart from SDL's joystick ids, so the two never
// collide.
constexpr uint32_t kVirtualPadBit = 0x80000000u;

// A trigger counts as a button pressed past half way, and released below
// 40%: without the gap, a finger resting at half way presses it every frame.
constexpr float kTriggerPress = 0.5f;
constexpr float kTriggerRelease = 0.4f;

// SDL stops a rumble after the duration it was given, so one that is to hold
// is renewed well before it runs out.
constexpr uint32_t kRumbleMs = 1000;
constexpr int64_t kRumbleRenewNs = 500'000'000;
// A pad reporting its motion reports hundreds of times a second. This long
// without a word and it has gone quiet: out of range, or its battery dead,
// which over Bluetooth takes up to 20 s to show as a disconnection -- all that
// time with a stick held wherever it was last heard.
constexpr int64_t kPadSilenceNs = 500'000'000;

using Action = PhKeyRecord::Action;

// The scopes an event at `scope` changes: the scope itself and the wider ones
// it is also part of. System follows the others only while it is not read
// from the operating system -- then it is the same as Application.
uint8_t reach(PhInputScope scope, bool globalActive) {
  const uint8_t system =
      globalActive ? 0 : phInputScopeBit(PhInputScope::System);
  switch (scope) {
  case PhInputScope::View:
    return phInputScopeBit(PhInputScope::View) |
           phInputScopeBit(PhInputScope::Application) | system;
  case PhInputScope::Application:
    return phInputScopeBit(PhInputScope::Application) | system;
  case PhInputScope::System:
    return phInputScopeBit(PhInputScope::System);
  }
  return 0;
}

// What a release at `scope` clears: what a press there sets, and the
// narrower scopes too -- a key pressed in a view whose release arrives after
// the view let the keyboard go must not stay down in the view.
uint8_t releaseReach(PhInputScope scope, bool globalActive) {
  uint8_t bits = reach(scope, globalActive);
  if (scope == PhInputScope::Application)
    bits |= phInputScopeBit(PhInputScope::View);
  return bits;
}

float stick(int16_t value) {
  return std::clamp(static_cast<float>(value) / 32767.0f, -1.0f, 1.0f);
}

float trigger(int16_t value) {
  return std::clamp(static_cast<float>(value) / 32767.0f, 0.0f, 1.0f);
}

template <typename Record>
std::vector<Record> since(const std::deque<Record> &records, uint64_t cursor) {
  std::vector<Record> out;
  for (const auto &record : records)
    if (record.sequence > cursor)
      out.push_back(record);
  return out;
}

// What a key does to a line of text, by the habits of the system; nothing for
// one that has no part in it, or that makes a character.
std::optional<PhTextInput> editingKey(const SDL_KeyboardEvent &key) {
  using Kind = PhTextInput::Kind;
  PhTextInput input;
  input.select = (key.mod & SDL_KMOD_SHIFT) != 0;
#ifdef __APPLE__
  const bool command = (key.mod & SDL_KMOD_GUI) != 0;
  input.word = (key.mod & SDL_KMOD_ALT) != 0;
  const bool toEnds = command;
#else
  // With Alt it is AltGr, which makes characters.
  const bool command =
      (key.mod & SDL_KMOD_CTRL) != 0 && (key.mod & SDL_KMOD_ALT) == 0;
  input.word = command;
  const bool toEnds = false;
#endif
  const auto as = [&](Kind kind) {
    input.kind = kind;
    return input;
  };
  switch (key.key) {
  case SDLK_LEFT:
    return as(toEnds ? Kind::Start : Kind::Left);
  case SDLK_RIGHT:
    return as(toEnds ? Kind::End : Kind::Right);
  case SDLK_HOME:
    return as(Kind::Start);
  case SDLK_END:
    return as(Kind::End);
  case SDLK_UP:
    return as(toEnds ? Kind::Start : Kind::Up);
  case SDLK_DOWN:
    return as(toEnds ? Kind::End : Kind::Down);
  case SDLK_TAB:
    // With the system's own key beside it, it goes to another window.
    if (key.mod & (SDL_KMOD_ALT | SDL_KMOD_CTRL | SDL_KMOD_GUI))
      return std::nullopt;
    return as(Kind::Next);
  case SDLK_BACKSPACE:
    return as(Kind::Erase);
  case SDLK_DELETE:
    return as(Kind::EraseForward);
  case SDLK_RETURN:
  case SDLK_KP_ENTER:
    return as(Kind::Accept);
  case SDLK_ESCAPE:
    return as(Kind::Cancel);
  default:
    break;
  }
  if (!command)
    return std::nullopt;
  switch (key.key) {
  case SDLK_A:
    return as(Kind::SelectAll);
  case SDLK_C:
    return as(Kind::Copy);
  case SDLK_X:
    return as(Kind::Cut);
  case SDLK_V: {
    char *pasted = SDL_GetClipboardText();
    input.text = pasted ? pasted : "";
    SDL_free(pasted);
    return as(Kind::Insert);
  }
  default:
    return std::nullopt;
  }
}

thread_local bool tlsDispatching = false;

} // namespace

struct PhInputServer::Impl {
  struct Pad {
    PhGamepadInfo info;
    SDL_Gamepad *handle = nullptr;
    std::array<float, kPhGamepadAxisCount> axes{};
    uint64_t buttons = 0;
    bool stateDirty = false; // axes moved since the last State told

    int motionWants = 0;
    bool motionOn = false;
    int64_t heardNs = 0; // the last report, once it has reported its motion
    bool silent = false; // gone quiet: told as at rest until heard again
    float rumble[2] = {0.0f, 0.0f};
    bool rumbleDirty = false;
    int64_t rumbleSentNs = 0;
    float light[3] = {0.0f, 0.0f, 0.0f};
    bool lightDirty = false;
    bool lightRefusalLogged = false;
  };

  // Something for a virtual pad, done on the update() thread so it reaches
  // listeners the same way an SDL pad's does.
  struct VirtualCommand {
    PhGamepadEvent::Kind kind;
    uint32_t pad;
    std::string name;
    std::array<float, kPhGamepadAxisCount> axes{};
    uint64_t buttons = 0;
    PhVector3f accel = PhVector3f(0.0f, 0.0f, 0.0f);
    PhVector3f gyro = PhVector3f(0.0f, 0.0f, 0.0f);
  };

  struct Listener {
    ListenerId id;
    GamepadListener fn;
    bool greeted = false;
  };

  // Keys, pointers, pads and the names records point at.
  mutable std::mutex mutex;
  std::array<std::bitset<kPhKeyCount>, kScopeCount> keysDown;
  std::deque<PhKeyRecord> keyRecords;
  uint64_t keySequence = 0;
  std::array<uint8_t, kScopeCount> buttonsDown{};
  std::deque<PhPointerRecord> pointerRecords;
  uint64_t pointerSequence = 0;
  std::vector<std::string> deviceNames{""};
  std::vector<std::string> surfaceNames{""};
  bool globalActive = false;
  std::string globalStatus;

  std::vector<Pad> pads; // in connection order
  std::vector<VirtualCommand> virtualCommands;
  uint32_t nextVirtual = 1;
  std::vector<PhGamepadEvent> outbox; // update() thread only

  std::mutex listenerMutex;
  std::vector<Listener> listeners;
  ListenerId nextListener = 1;
  // Held while listeners run, so removing one can wait until it is not.
  std::mutex dispatchMutex;

  std::mutex globalMutex;
  std::unique_ptr<PhGlobalInput> global;

  // ── Names ──────────────────────────────────────────────────────────────
  static uint32_t intern(std::vector<std::string> &names, std::string_view name,
                         uint32_t limit) {
    if (name.empty())
      return 0;
    for (size_t i = 1; i < names.size(); ++i)
      if (names[i] == name)
        return static_cast<uint32_t>(i);
    if (names.size() >= limit)
      return 0;
    names.emplace_back(name);
    return static_cast<uint32_t>(names.size() - 1);
  }

  // ── Keys ───────────────────────────────────────────────────────────────
  // With `mutex` held.
  void recordKey(PhKey key, Action action, uint8_t scopes, uint16_t device) {
    PhKeyRecord record;
    record.sequence = ++keySequence;
    record.key = key;
    record.action = action;
    record.scopes = scopes;
    record.device = device;
    record.timeNs = PhHostClock::now();
    keyRecords.push_back(record);
    while (keyRecords.size() > kKeyHistory)
      keyRecords.pop_front();
  }

  void releaseKeysLocked(uint8_t bits) {
    for (size_t k = 0; k < kPhKeyCount; ++k) {
      uint8_t changed = 0;
      for (size_t s = 0; s < kScopeCount; ++s)
        if ((bits & (1u << s)) && keysDown[s].test(k)) {
          keysDown[s].reset(k);
          changed |= static_cast<uint8_t>(1u << s);
        }
      if (changed)
        recordKey(static_cast<PhKey>(k), Action::Release, changed, 0);
    }
  }

  // ── Pointers ───────────────────────────────────────────────────────────
  void recordPointer(PhPointerRecord record) {
    record.sequence = ++pointerSequence;
    if (record.timeNs == 0)
      record.timeNs = PhHostClock::now();
    pointerRecords.push_back(record);
    while (pointerRecords.size() > kPointerHistory)
      pointerRecords.pop_front();
    // Routed on to the scenes by the main thread (PhPointerRouting); keys are
    // read from here by the scenes themselves.
    PhEngine::instance().wake();
  }

  void releasePointerLocked(uint8_t bits) {
    for (uint8_t b = 0; b < 8; ++b) {
      uint8_t changed = 0;
      for (size_t s = 0; s < kScopeCount; ++s)
        if ((bits & (1u << s)) && (buttonsDown[s] & (1u << b))) {
          buttonsDown[s] &= static_cast<uint8_t>(~(1u << b));
          changed |= static_cast<uint8_t>(1u << s);
        }
      if (changed) {
        PhPointerRecord record;
        record.kind = PhPointerRecord::Kind::Release;
        record.button = static_cast<PhMouseButton>(b);
        record.scopes = changed;
        recordPointer(record);
      }
    }
  }

  // ── Fingers and text (update() thread) ─────────────────────────────────
  struct Finger {
    SDL_TouchID touch = 0;
    SDL_FingerID id = 0;
    SDL_WindowID window = 0;
    uint16_t number = 0;
  };
  std::vector<Finger> fingers; // that are down
  SDL_WindowID textWindow = 0;
  SDL_Rect textArea{};
  std::vector<PhTextInput> typed;

  // The lowest number that is free: the first finger down is 1.
  uint16_t freeFinger() const {
    uint16_t number = 1;
    while (std::ranges::find(fingers, number, &Finger::number) != fingers.end())
      ++number;
    return number;
  }

  // ── Pads (update() thread; `mutex` held where noted) ───────────────────
  Pad *findPad(uint32_t id) {
    for (auto &pad : pads)
      if (pad.info.id == id)
        return &pad;
    return nullptr;
  }
  const Pad *findPad(uint32_t id) const {
    for (const auto &pad : pads)
      if (pad.info.id == id)
        return &pad;
    return nullptr;
  }

  PhGamepadEvent stateEvent(const Pad &pad, PhGamepadEvent::Kind kind) const {
    PhGamepadEvent event;
    event.kind = kind;
    event.pad = pad.info.id;
    event.timeNs = PhHostClock::now();
    if (!pad.silent) {
      event.axes = pad.axes;
      event.buttons = pad.buttons;
    }
    return event;
  }

  // Word from a pad. Only motion starts the watch: a pad without it says
  // nothing while nothing changes, which is not silence.
  void heard(Pad &pad, bool motion) {
    if (motion || pad.heardNs != 0)
      pad.heardNs = PhHostClock::now();
    if (!pad.silent)
      return;
    pad.silent = false;
    pad.stateDirty = true;
    PH_LOG_INFO("Gamepad {} heard from again", pad.info.name);
  }

  void watchForSilence(Pad &pad, int64_t now) {
    if (pad.silent || pad.heardNs == 0 || now - pad.heardNs < kPadSilenceNs)
      return;
    pad.silent = true;
    pad.stateDirty = false;
    PH_LOG_WARN("Gamepad {} has gone quiet: taken as at rest", pad.info.name);
    outbox.push_back(stateEvent(pad, PhGamepadEvent::Kind::State));
  }

  // An axis moved: the state is told once per batch, unless it pressed or
  // released a trigger, which is an edge and is told on its own.
  void setAxis(Pad &pad, PhGamepadAxis axis, float value) {
    const auto i = static_cast<size_t>(axis);
    if (pad.axes[i] == value)
      return;
    pad.axes[i] = value;
    pad.stateDirty = true;
    const PhGamepadButton as =
        axis == PhGamepadAxis::LeftTrigger    ? PhGamepadButton::LeftTrigger
        : axis == PhGamepadAxis::RightTrigger ? PhGamepadButton::RightTrigger
                                              : PhGamepadButton::South;
    if (as == PhGamepadButton::South)
      return;
    const bool was = pad.buttons & phGamepadBit(as);
    const bool now = was ? value >= kTriggerRelease : value >= kTriggerPress;
    if (now != was)
      setButtons(pad, now ? pad.buttons | phGamepadBit(as)
                          : pad.buttons & ~phGamepadBit(as));
  }

  // A button changed: told at once, after whatever the axes did before it,
  // so a press and release within one batch are both seen.
  void setButtons(Pad &pad, uint64_t buttons) {
    if (pad.buttons == buttons)
      return;
    flushState(pad);
    pad.buttons = buttons;
    outbox.push_back(stateEvent(pad, PhGamepadEvent::Kind::State));
  }

  void flushState(Pad &pad) {
    if (!pad.stateDirty)
      return;
    pad.stateDirty = false;
    outbox.push_back(stateEvent(pad, PhGamepadEvent::Kind::State));
  }

  void connectPad(Pad pad) {
    pad.stateDirty = false;
    PhGamepadEvent event = stateEvent(pad, PhGamepadEvent::Kind::Connected);
    PH_LOG_INFO("Gamepad connected: {} ({})", pad.info.name, pad.info.type);
    {
      std::lock_guard lock(mutex);
      pads.push_back(std::move(pad));
    }
    outbox.push_back(event);
  }

  void disconnectPad(uint32_t id) {
    std::lock_guard lock(mutex);
    auto it = std::ranges::find_if(
        pads, [id](const Pad &pad) { return pad.info.id == id; });
    if (it == pads.end())
      return;
    PH_LOG_INFO("Gamepad disconnected: {}", it->info.name);
    if (it->handle)
      SDL_CloseGamepad(it->handle);
    PhGamepadEvent event;
    event.kind = PhGamepadEvent::Kind::Disconnected;
    event.pad = id;
    event.timeNs = PhHostClock::now();
    pads.erase(it);
    outbox.push_back(event);
  }

  void openSdlPad(SDL_JoystickID id) {
    if (findPad(id))
      return;
    SDL_Gamepad *handle = SDL_OpenGamepad(id);
    if (!handle) {
      PH_LOG_WARN("Gamepad {} could not be opened: {}", id, SDL_GetError());
      return;
    }
    Pad pad;
    pad.handle = handle;
    pad.info.id = id;
    const char *name = SDL_GetGamepadName(handle);
    pad.info.name = name ? name : "Gamepad";
    const char *type = SDL_GetGamepadStringForType(SDL_GetGamepadType(handle));
    pad.info.type = type ? type : "unknown";
    pad.info.hasMotion = SDL_GamepadHasSensor(handle, SDL_SENSOR_ACCEL) ||
                         SDL_GamepadHasSensor(handle, SDL_SENSOR_GYRO);
    const SDL_PropertiesID props = SDL_GetGamepadProperties(handle);
    pad.info.hasRumble = SDL_GetBooleanProperty(
        props, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    pad.info.hasLight = SDL_GetBooleanProperty(
        props, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
    pad.axes[0] = stick(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_LEFTX));
    pad.axes[1] = -stick(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_LEFTY));
    pad.axes[2] = stick(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_RIGHTX));
    pad.axes[3] = -stick(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_RIGHTY));
    pad.axes[4] =
        trigger(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    pad.axes[5] =
        trigger(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
      if (SDL_GetGamepadButton(handle, static_cast<SDL_GamepadButton>(b)))
        pad.buttons |= uint64_t{1} << b;
    if (pad.axes[4] >= kTriggerPress)
      pad.buttons |= phGamepadBit(PhGamepadButton::LeftTrigger);
    if (pad.axes[5] >= kTriggerPress)
      pad.buttons |= phGamepadBit(PhGamepadButton::RightTrigger);
    connectPad(std::move(pad));
  }

  // The pads' outputs as asked from any thread: motion on or off, rumble,
  // light. SDL pads only -- a virtual pad has none of them.
  void applyOutputs() {
    std::lock_guard lock(mutex);
    const int64_t now = PhHostClock::now();
    for (auto &pad : pads) {
      if (!pad.handle)
        continue;
      const bool wantMotion = pad.motionWants > 0 && pad.info.hasMotion;
      if (wantMotion != pad.motionOn) {
        SDL_SetGamepadSensorEnabled(pad.handle, SDL_SENSOR_ACCEL, wantMotion);
        SDL_SetGamepadSensorEnabled(pad.handle, SDL_SENSOR_GYRO, wantMotion);
        pad.motionOn = wantMotion;
        if (!wantMotion) {
          pad.heardNs = 0; // it stops reporting because it was told to
          if (pad.silent) {
            pad.silent = false;
            pad.stateDirty = true;
          }
        }
      }
      const bool rumbling = pad.rumble[0] > 0.0f || pad.rumble[1] > 0.0f;
      if (pad.info.hasRumble &&
          (pad.rumbleDirty ||
           (rumbling && now - pad.rumbleSentNs > kRumbleRenewNs))) {
        auto level = [](float v) {
          return static_cast<Uint16>(std::lround(v * 65535.0f));
        };
        SDL_RumbleGamepad(pad.handle, level(pad.rumble[0]),
                          level(pad.rumble[1]), rumbling ? kRumbleMs : 0);
        pad.rumbleSentNs = now;
      }
      pad.rumbleDirty = false;
      if (pad.lightDirty) {
        pad.lightDirty = false;
        auto channel = [](float v) {
          return static_cast<Uint8>(std::lround(v * 255.0f));
        };
        if (!pad.info.hasLight ||
            !SDL_SetGamepadLED(pad.handle, channel(pad.light[0]),
                               channel(pad.light[1]), channel(pad.light[2]))) {
          // Outside the macro's arguments: a directive inside them is not
          // portable, and MSVC refuses it.
#ifdef __linux__
          constexpr const char *hint = " (on Linux that needs read-write "
                                       "access to its /dev/hidraw device)";
#else
          constexpr const char *hint = "";
#endif
          if (!pad.lightRefusalLogged)
            PH_LOG_WARN("Gamepad '{}' cannot set its light{}", pad.info.name,
                        hint);
          pad.lightRefusalLogged = true;
        }
      }
    }
  }

  void runVirtualCommands() {
    std::vector<VirtualCommand> commands;
    {
      std::lock_guard lock(mutex);
      commands.swap(virtualCommands);
    }
    for (auto &command : commands) {
      switch (command.kind) {
      case PhGamepadEvent::Kind::Connected: {
        Pad pad;
        pad.info.id = command.pad;
        pad.info.name = command.name;
        pad.info.type = "virtual";
        pad.info.hasMotion = true;
        pad.info.isVirtual = true;
        connectPad(std::move(pad));
        break;
      }
      case PhGamepadEvent::Kind::Disconnected:
        disconnectPad(command.pad);
        break;
      case PhGamepadEvent::Kind::State: {
        std::lock_guard lock(mutex);
        if (Pad *pad = findPad(command.pad)) {
          heard(*pad, false);
          for (size_t i = 0; i < kPhGamepadAxisCount; ++i)
            setAxis(*pad, static_cast<PhGamepadAxis>(i), command.axes[i]);
          // Triggers that crossed are already in; the rest come as given.
          constexpr uint64_t triggers =
              phGamepadBit(PhGamepadButton::LeftTrigger) |
              phGamepadBit(PhGamepadButton::RightTrigger);
          setButtons(*pad,
                     (command.buttons & ~triggers) | (pad->buttons & triggers));
          flushState(*pad);
        }
        break;
      }
      case PhGamepadEvent::Kind::Motion: {
        {
          std::lock_guard lock(mutex);
          if (Pad *pad = findPad(command.pad))
            heard(*pad, true);
        }
        PhGamepadEvent event;
        event.kind = PhGamepadEvent::Kind::Motion;
        event.pad = command.pad;
        event.timeNs = PhHostClock::now();
        event.accel = command.accel;
        event.gyro = command.gyro;
        event.hasAccel = event.hasGyro = true;
        outbox.push_back(event);
        break;
      }
      }
    }
  }

  // Tell listeners: a new one first hears of every pad already there.
  void dispatch() {
    std::lock_guard dispatching(dispatchMutex);
    std::vector<Listener> current;
    std::vector<ListenerId> greeting;
    {
      std::lock_guard lock(listenerMutex);
      for (auto &listener : listeners) {
        if (!listener.greeted) {
          listener.greeted = true;
          greeting.push_back(listener.id);
        }
        current.push_back(listener);
      }
    }
    std::vector<PhGamepadEvent> events;
    events.swap(outbox);
    std::vector<PhGamepadEvent> hello;
    if (!greeting.empty()) {
      std::lock_guard lock(mutex);
      for (const auto &pad : pads)
        hello.push_back(stateEvent(pad, PhGamepadEvent::Kind::Connected));
    }
    tlsDispatching = true;
    for (const auto &listener : current) {
      const bool isNew =
          std::ranges::find(greeting, listener.id) != greeting.end();
      // What happened this batch is already in the hello's state.
      for (const auto &event : isNew ? hello : events)
        listener.fn(event);
    }
    tlsDispatching = false;
  }
};

PhInputServer::PhInputServer() : _impl(std::make_unique<Impl>()) {}

PhInputServer::~PhInputServer() { finalize(); }

bool PhInputServer::initialize() {
  // Pads already plugged in when SDL started; one plugged in later arrives
  // as an event.
  if (SDL_WasInit(SDL_INIT_GAMEPAD)) {
    int count = 0;
    if (SDL_JoystickID *ids = SDL_GetGamepads(&count)) {
      for (int i = 0; i < count; ++i)
        _impl->openSdlPad(ids[i]);
      SDL_free(ids);
    }
  }
  applySettings();
  return true;
}

void PhInputServer::finalize() {
  {
    std::lock_guard lock(_impl->globalMutex);
    if (_impl->global) {
      _impl->global->stop();
      _impl->global.reset();
    }
  }
  {
    std::lock_guard lock(_impl->listenerMutex);
    _impl->listeners.clear();
  }
  std::lock_guard lock(_impl->mutex);
  for (auto &pad : _impl->pads)
    if (pad.handle)
      SDL_CloseGamepad(pad.handle);
  _impl->pads.clear();
  _impl->outbox.clear();
}

void PhInputServer::update() {
  if (SDL_WasInit(SDL_INIT_EVENTS)) {
    SDL_Event event;
    while (SDL_PollEvent(&event))
      handleSdlEvent(event);
  }
  _impl->runVirtualCommands();
  {
    std::lock_guard lock(_impl->mutex);
    const int64_t now = PhHostClock::now();
    for (auto &pad : _impl->pads) {
      _impl->watchForSilence(pad, now);
      _impl->flushState(pad);
    }
  }
  _impl->dispatch();
  _impl->applyOutputs();
}

void PhInputServer::handleSdlEvent(const SDL_Event &e) {
  // On its canvas, in that canvas's pixels.
  auto placed = [this](PhPointerRecord record, SDL_WindowID window, float x,
                       float y) {
    record.window = window;
    std::string surface;
    if (auto hit = PhEngine::instance()
                       .getSubsystem<PhOutputServer>()
                       .locateWindowPoint(window, x, y)) {
      record.hasPosition = true;
      record.x = hit->x;
      record.y = hit->y;
      surface = hit->sceneId + "/" + hit->canvasId;
    }
    submitPointer(PhInputScope::View, record, surface);
  };
  auto pointer = [&](PhPointerRecord::Kind kind, SDL_WindowID window, float x,
                     float y, PhMouseButton button, float dx = 0,
                     float dy = 0) {
    PhPointerRecord record;
    record.kind = kind;
    record.button = button;
    record.dx = dx;
    record.dy = dy;
    placed(record, window, x, y);
  };
  // SDL has the first finger move a mouse as well, for programs that know of
  // nothing else: heard as a finger already.
  const auto isFinger = [](SDL_MouseID mouse) {
    return mouse == SDL_TOUCH_MOUSEID;
  };
  auto finger = [&](PhPointerRecord::Kind kind) {
    using Finger = Impl::Finger;
    auto &fingers = _impl->fingers;
    auto it = std::ranges::find_if(fingers, [&](const Finger &f) {
      return f.touch == e.tfinger.touchID && f.id == e.tfinger.fingerID;
    });
    if (kind == PhPointerRecord::Kind::Press) {
      if (it != fingers.end())
        return;
      fingers.push_back({e.tfinger.touchID, e.tfinger.fingerID,
                         e.tfinger.windowID, _impl->freeFinger()});
      it = fingers.end() - 1;
    } else if (it == fingers.end()) {
      return;
    }
    PhPointerRecord record;
    record.kind = kind;
    record.finger = it->number;
    record.canceled = e.type == SDL_EVENT_FINGER_CANCELED;
    // Of the window it went down on, which it stays with.
    const SDL_WindowID window = it->window;
    if (kind == PhPointerRecord::Kind::Release)
      fingers.erase(it);
    int width = 0, height = 0;
    if (SDL_Window *under = SDL_GetWindowFromID(window))
      SDL_GetWindowSize(under, &width, &height);
    record.dx = e.tfinger.dx * static_cast<float>(width);
    record.dy = e.tfinger.dy * static_cast<float>(height);
    placed(record, window, e.tfinger.x * static_cast<float>(width),
           e.tfinger.y * static_cast<float>(height));
  };
  auto key = [&](PhKeyRecord::Action action) {
    const auto code = static_cast<uint32_t>(e.key.scancode);
    if (code < kPhKeyCount)
      submitKey(PhInputScope::View, static_cast<PhKey>(code), action);
  };
  switch (e.type) {
  case SDL_EVENT_QUIT:
    // SIGINT / SIGTERM, which SDL turns into this event. A front end that
    // runs the engine's loop stops (PhEngine::run); the editor runs its own.
    PhEngine::instance().quit();
    break;
  case SDL_EVENT_GAMEPAD_ADDED:
    _impl->openSdlPad(e.gdevice.which);
    break;
  case SDL_EVENT_GAMEPAD_REMOVED:
    _impl->disconnectPad(e.gdevice.which);
    break;
  case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
    std::lock_guard lock(_impl->mutex);
    Impl::Pad *pad = _impl->findPad(e.gaxis.which);
    if (!pad)
      break;
    _impl->heard(*pad, false);
    switch (e.gaxis.axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
      _impl->setAxis(*pad, PhGamepadAxis::LeftX, stick(e.gaxis.value));
      break;
    case SDL_GAMEPAD_AXIS_LEFTY:
      _impl->setAxis(*pad, PhGamepadAxis::LeftY, -stick(e.gaxis.value));
      break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
      _impl->setAxis(*pad, PhGamepadAxis::RightX, stick(e.gaxis.value));
      break;
    case SDL_GAMEPAD_AXIS_RIGHTY:
      _impl->setAxis(*pad, PhGamepadAxis::RightY, -stick(e.gaxis.value));
      break;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
      _impl->setAxis(*pad, PhGamepadAxis::LeftTrigger, trigger(e.gaxis.value));
      break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
      _impl->setAxis(*pad, PhGamepadAxis::RightTrigger, trigger(e.gaxis.value));
      break;
    default:
      break;
    }
    break;
  }
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
  case SDL_EVENT_GAMEPAD_BUTTON_UP: {
    std::lock_guard lock(_impl->mutex);
    Impl::Pad *pad = _impl->findPad(e.gbutton.which);
    if (!pad || e.gbutton.button >= SDL_GAMEPAD_BUTTON_COUNT)
      break;
    _impl->heard(*pad, false);
    const uint64_t bit = uint64_t{1} << e.gbutton.button;
    _impl->setButtons(*pad, e.gbutton.down ? pad->buttons | bit
                                           : pad->buttons & ~bit);
    break;
  }
  case SDL_EVENT_GAMEPAD_SENSOR_UPDATE: {
    {
      std::lock_guard lock(_impl->mutex);
      if (Impl::Pad *pad = _impl->findPad(e.gsensor.which))
        _impl->heard(*pad, true);
    }
    PhGamepadEvent event;
    event.kind = PhGamepadEvent::Kind::Motion;
    event.pad = e.gsensor.which;
    event.timeNs = PhHostClock::now();
    const PhVector3f v(e.gsensor.data[0], e.gsensor.data[1], e.gsensor.data[2]);
    if (e.gsensor.sensor == SDL_SENSOR_ACCEL) {
      event.accel = v;
      event.hasAccel = true;
    } else if (e.gsensor.sensor == SDL_SENSOR_GYRO) {
      event.gyro = v;
      event.hasGyro = true;
    } else {
      break;
    }
    _impl->outbox.push_back(event);
    break;
  }
  // Keys on the engine's own windows: an output window shows a scene, so
  // what is typed at it is typed at that scene.
  case SDL_EVENT_KEY_DOWN:
    if (_impl->textWindow != 0 && e.key.windowID == _impl->textWindow) {
      if (auto input = editingKey(e.key))
        _impl->typed.push_back(std::move(*input));
      break;
    }
    key(e.key.repeat ? Action::Repeat : Action::Press);
    break;
  case SDL_EVENT_KEY_UP:
    key(Action::Release);
    break;
  // The pointer on an output window: traced back through the composite to
  // the canvas under it, in that canvas's pixels.
  case SDL_EVENT_MOUSE_MOTION:
    if (isFinger(e.motion.which))
      break;
    pointer(PhPointerRecord::Kind::Move, e.motion.windowID, e.motion.x,
            e.motion.y, PhMouseButton::Left, e.motion.xrel, e.motion.yrel);
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    if (isFinger(e.button.which))
      break;
    PhMouseButton button = PhMouseButton::Left;
    switch (e.button.button) {
    case SDL_BUTTON_RIGHT:
      button = PhMouseButton::Right;
      break;
    case SDL_BUTTON_MIDDLE:
      button = PhMouseButton::Middle;
      break;
    case SDL_BUTTON_X1:
      button = PhMouseButton::Back;
      break;
    case SDL_BUTTON_X2:
      button = PhMouseButton::Forward;
      break;
    default:
      break;
    }
    pointer(e.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                ? PhPointerRecord::Kind::Press
                : PhPointerRecord::Kind::Release,
            e.button.windowID, e.button.x, e.button.y, button);
    break;
  }
  case SDL_EVENT_MOUSE_WHEEL:
    pointer(PhPointerRecord::Kind::Wheel, e.wheel.windowID, e.wheel.mouse_x,
            e.wheel.mouse_y, PhMouseButton::Left, e.wheel.x, e.wheel.y);
    break;
  case SDL_EVENT_FINGER_DOWN:
    finger(PhPointerRecord::Kind::Press);
    break;
  case SDL_EVENT_FINGER_MOTION:
    finger(PhPointerRecord::Kind::Move);
    break;
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
    finger(PhPointerRecord::Kind::Release);
    break;
  case SDL_EVENT_TEXT_INPUT:
    if (_impl->textWindow != 0 && e.text.windowID == _impl->textWindow) {
      PhTextInput input;
      input.text = e.text.text ? e.text.text : "";
      _impl->typed.push_back(std::move(input));
    }
    break;
  case SDL_EVENT_TEXT_EDITING:
    if (_impl->textWindow != 0 && e.edit.windowID == _impl->textWindow) {
      PhTextInput input;
      input.kind = PhTextInput::Kind::Compose;
      input.text = e.edit.text ? e.edit.text : "";
      input.cursor = e.edit.start;
      _impl->typed.push_back(std::move(input));
    }
    break;
  case SDL_EVENT_WINDOW_FOCUS_LOST:
    if (e.window.windowID == _impl->textWindow)
      stopText();
    releaseKeys(PhInputScope::View);
    // Not the fingers: two people may each have one on a window of their own,
    // and the system says of each when it is lifted.
    releasePointer(PhInputScope::View);
    break;
  case SDL_EVENT_WINDOW_HIDDEN:
  case SDL_EVENT_WINDOW_DESTROYED: {
    if (e.window.windowID == _impl->textWindow)
      stopText();
    // Nobody will say so of those on a window that went.
    const auto gone = [&](const Impl::Finger &f) {
      return f.window == e.window.windowID;
    };
    std::vector<Impl::Finger> lost;
    std::ranges::copy_if(_impl->fingers, std::back_inserter(lost), gone);
    std::erase_if(_impl->fingers, gone);
    for (const Impl::Finger &f : lost) {
      PhPointerRecord record;
      record.kind = PhPointerRecord::Kind::Release;
      record.finger = f.number;
      record.canceled = true;
      submitPointer(PhInputScope::View, record);
    }
    break;
  }
  default:
    break;
  }
}

// ── Keys ─────────────────────────────────────────────────────────────────────

void PhInputServer::submitKey(PhInputScope scope, PhKey key, Action action,
                              std::string_view device) {
  const auto k = static_cast<size_t>(key);
  if (key == PhKey::None || k >= kPhKeyCount)
    return;
  std::lock_guard lock(_impl->mutex);
  const auto deviceId =
      static_cast<uint16_t>(Impl::intern(_impl->deviceNames, device, 0xFFFF));
  if (action == Action::Release) {
    const uint8_t bits = releaseReach(scope, _impl->globalActive);
    uint8_t changed = 0;
    for (size_t s = 0; s < kScopeCount; ++s)
      if ((bits & (1u << s)) && _impl->keysDown[s].test(k)) {
        _impl->keysDown[s].reset(k);
        changed |= static_cast<uint8_t>(1u << s);
      }
    if (changed)
      _impl->recordKey(key, Action::Release, changed, deviceId);
    return;
  }
  const uint8_t bits = reach(scope, _impl->globalActive);
  uint8_t pressed = 0, repeated = 0;
  for (size_t s = 0; s < kScopeCount; ++s) {
    if (!(bits & (1u << s)))
      continue;
    if (_impl->keysDown[s].test(k)) {
      repeated |= static_cast<uint8_t>(1u << s);
    } else {
      _impl->keysDown[s].set(k);
      pressed |= static_cast<uint8_t>(1u << s);
    }
  }
  if (pressed)
    _impl->recordKey(key, Action::Press, pressed, deviceId);
  if (repeated && action == Action::Repeat)
    _impl->recordKey(key, Action::Repeat, repeated, deviceId);
}

void PhInputServer::releaseKeys(PhInputScope scope) {
  std::lock_guard lock(_impl->mutex);
  uint8_t bits = phInputScopeBit(scope);
  if (scope == PhInputScope::Application)
    bits |= phInputScopeBit(PhInputScope::View);
  if (!_impl->globalActive && scope != PhInputScope::View)
    bits |= phInputScopeBit(PhInputScope::System);
  _impl->releaseKeysLocked(bits);
}

bool PhInputServer::isKeyDown(PhKey key, PhInputScope scope) const {
  const auto k = static_cast<size_t>(key);
  const auto s = static_cast<size_t>(scope);
  if (k >= kPhKeyCount || s >= kScopeCount)
    return false;
  std::lock_guard lock(_impl->mutex);
  return _impl->keysDown[s].test(k);
}

std::vector<PhKey> PhInputServer::getKeysDown(PhInputScope scope) const {
  std::vector<PhKey> keys;
  const auto s = static_cast<size_t>(scope);
  if (s >= kScopeCount)
    return keys;
  std::lock_guard lock(_impl->mutex);
  for (size_t k = 0; k < kPhKeyCount; ++k)
    if (_impl->keysDown[s].test(k))
      keys.push_back(static_cast<PhKey>(k));
  return keys;
}

uint64_t PhInputServer::keyCursor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->keySequence;
}

std::vector<PhKeyRecord> PhInputServer::keyRecordsSince(uint64_t cursor) const {
  std::lock_guard lock(_impl->mutex);
  return since(_impl->keyRecords, cursor);
}

// ── Pointers ─────────────────────────────────────────────────────────────────

void PhInputServer::submitPointer(PhInputScope scope, PhPointerRecord record,
                                  std::string_view surface,
                                  std::string_view device) {
  std::lock_guard lock(_impl->mutex);
  record.device =
      static_cast<uint16_t>(Impl::intern(_impl->deviceNames, device, 0xFFFF));
  record.surface = Impl::intern(_impl->surfaceNames, surface, 0xFFFFFFFF);
  const auto b = static_cast<unsigned>(record.button);
  if (record.finger > 1) {
    // There is one left button, and it is the first finger's.
    record.scopes = reach(scope, _impl->globalActive);
  } else if (record.kind == PhPointerRecord::Kind::Press ||
             record.kind == PhPointerRecord::Kind::Release) {
    const bool press = record.kind == PhPointerRecord::Kind::Press;
    const uint8_t bits = press ? reach(scope, _impl->globalActive)
                               : releaseReach(scope, _impl->globalActive);
    uint8_t changed = 0;
    for (size_t s = 0; s < kScopeCount; ++s) {
      if (!(bits & (1u << s)))
        continue;
      const bool down = _impl->buttonsDown[s] & (1u << b);
      if (down == press)
        continue;
      _impl->buttonsDown[s] =
          static_cast<uint8_t>(press ? _impl->buttonsDown[s] | (1u << b)
                                     : _impl->buttonsDown[s] & ~(1u << b));
      changed |= static_cast<uint8_t>(1u << s);
    }
    // A finger's is told also while a mouse has the button down: they are two.
    if (record.finger != 0)
      changed |= reach(scope, _impl->globalActive);
    if (!changed)
      return;
    record.scopes = changed;
  } else {
    record.scopes = reach(scope, _impl->globalActive);
  }
  _impl->recordPointer(record);
}

void PhInputServer::releasePointer(PhInputScope scope) {
  std::lock_guard lock(_impl->mutex);
  uint8_t bits = phInputScopeBit(scope);
  if (scope == PhInputScope::Application)
    bits |= phInputScopeBit(PhInputScope::View);
  if (!_impl->globalActive && scope != PhInputScope::View)
    bits |= phInputScopeBit(PhInputScope::System);
  _impl->releasePointerLocked(bits);
}

// ── Text ────────────────────────────────────────────────────────────────────

void PhInputServer::startText(uint32_t window) {
  SDL_Window *at = window ? SDL_GetWindowFromID(window) : nullptr;
  if (!at || _impl->textWindow == window)
    return;
  stopText();
  // A touch does not give a window the keyboard everywhere.
  if (!(SDL_GetWindowFlags(at) & SDL_WINDOW_INPUT_FOCUS))
    SDL_RaiseWindow(at);
  if (!SDL_StartTextInput(at)) {
    PH_LOG_WARN("Nothing can be typed at the window '{}': {}",
                SDL_GetWindowTitle(at), SDL_GetError());
    return;
  }
  _impl->textWindow = window;
  _impl->textArea = {};
}

void PhInputServer::stopText() {
  if (_impl->textWindow == 0)
    return;
  if (SDL_Window *at = SDL_GetWindowFromID(_impl->textWindow)) {
    SDL_ClearComposition(at);
    SDL_StopTextInput(at);
  }
  _impl->textWindow = 0;
}

uint32_t PhInputServer::textWindow() const { return _impl->textWindow; }

void PhInputServer::setTextArea(float x, float y, float width, float height) {
  SDL_Window *at =
      _impl->textWindow ? SDL_GetWindowFromID(_impl->textWindow) : nullptr;
  const SDL_Rect area{static_cast<int>(std::floor(x)),
                      static_cast<int>(std::floor(y)),
                      std::max(1, static_cast<int>(std::ceil(width))),
                      std::max(1, static_cast<int>(std::ceil(height)))};
  if (!at || SDL_RectsEqual(&area, &_impl->textArea))
    return;
  _impl->textArea = area;
  SDL_SetTextInputArea(at, &area, 0);
}

std::vector<PhTextInput> PhInputServer::takeText() {
  return std::exchange(_impl->typed, {});
}

void PhInputServer::setClipboardText(const std::string &text) {
  SDL_SetClipboardText(text.c_str());
}

bool PhInputServer::isMouseButtonDown(PhMouseButton button,
                                      PhInputScope scope) const {
  const auto s = static_cast<size_t>(scope);
  if (s >= kScopeCount)
    return false;
  std::lock_guard lock(_impl->mutex);
  return _impl->buttonsDown[s] & (1u << static_cast<unsigned>(button));
}

uint64_t PhInputServer::pointerCursor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pointerSequence;
}

std::vector<PhPointerRecord>
PhInputServer::pointerRecordsSince(uint64_t cursor) const {
  std::lock_guard lock(_impl->mutex);
  return since(_impl->pointerRecords, cursor);
}

std::string PhInputServer::getInputDeviceName(uint16_t device) const {
  std::lock_guard lock(_impl->mutex);
  return device < _impl->deviceNames.size() ? _impl->deviceNames[device]
                                            : std::string();
}

std::string PhInputServer::getInputSurfaceName(uint32_t surface) const {
  std::lock_guard lock(_impl->mutex);
  return surface < _impl->surfaceNames.size() ? _impl->surfaceNames[surface]
                                              : std::string();
}

// ── Global input ─────────────────────────────────────────────────────────────

bool PhInputServer::isGlobalInputActive() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->globalActive;
}

std::string PhInputServer::globalInputStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->globalStatus;
}

std::vector<std::string> PhInputServer::globalInputDevices() const {
  std::lock_guard lock(_impl->globalMutex);
  return _impl->global ? _impl->global->deviceNames()
                       : std::vector<std::string>();
}

std::string PhInputSettings::deviceOptions() const {
  std::string options;
  if (const auto *input = PhEngine::instance().findSubsystem<PhInputServer>())
    for (const std::string &name : input->globalInputDevices())
      options += (options.empty() ? "" : "\n") + name;
  return options;
}

void PhInputServer::applySettings() {
  const auto *settings = PhSettingsServer::section<PhInputSettings>();
  const bool wanted = settings && settings->globalInput;
  std::lock_guard globalLock(_impl->globalMutex);
  std::string status;
  bool active = static_cast<bool>(_impl->global);
  if (wanted && !_impl->global) {
    auto backend = PhGlobalInput::create(*this);
    std::string whyNot;
    if (!backend) {
      status = "Global input is not available on this platform yet.";
    } else if (!backend->start(whyNot)) {
      status = whyNot;
    } else {
      _impl->global = std::move(backend);
      active = true;
      PH_LOG_INFO("Global input: reading keys and pointers from the whole "
                  "system");
    }
    if (!status.empty())
      PH_LOG_WARN("Global input could not start: {}", status);
  } else if (!wanted && _impl->global) {
    _impl->global->stop();
    _impl->global.reset();
    active = false;
    PH_LOG_INFO("Global input: stopped");
  }
  if (_impl->global)
    _impl->global->setGrabbed(settings ? settings->grabDevices
                                       : std::vector<std::string>());

  std::lock_guard lock(_impl->mutex);
  _impl->globalStatus = status;
  if (_impl->globalActive == active)
    return;
  // Whatever System held came from the other source: it goes up, and the new
  // source reports what is down as it is next pressed.
  _impl->releaseKeysLocked(phInputScopeBit(PhInputScope::System));
  _impl->releasePointerLocked(phInputScopeBit(PhInputScope::System));
  _impl->globalActive = active;
}

void PhInputSettings::applied() {
  if (auto *server = PhEngine::instance().findSubsystem<PhInputServer>())
    server->applySettings();
}

// ── Gamepads ─────────────────────────────────────────────────────────────────

std::vector<PhGamepadInfo> PhInputServer::gamepads() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhGamepadInfo> infos;
  for (const auto &pad : _impl->pads)
    infos.push_back(pad.info);
  return infos;
}

bool PhInputServer::hasGamepads() const {
  std::lock_guard lock(_impl->mutex);
  return !_impl->pads.empty();
}

float PhInputServer::getGamepadAxis(uint32_t pad, PhGamepadAxis axis) const {
  const auto i = static_cast<size_t>(axis);
  std::lock_guard lock(_impl->mutex);
  const Impl::Pad *found = _impl->findPad(pad);
  return found && !found->silent && i < kPhGamepadAxisCount ? found->axes[i]
                                                            : 0.0f;
}

bool PhInputServer::isGamepadButtonDown(uint32_t pad,
                                        PhGamepadButton button) const {
  std::lock_guard lock(_impl->mutex);
  const Impl::Pad *found = _impl->findPad(pad);
  return found && !found->silent && (found->buttons & phGamepadBit(button));
}

std::string PhInputServer::gamepadOptions() const {
  std::string list;
  for (const auto &info : gamepads()) {
    if (list.find(info.name) != std::string::npos)
      continue;
    if (!list.empty())
      list += '\n';
    list += info.name;
  }
  return list;
}

PhInputServer::ListenerId
PhInputServer::addGamepadListener(GamepadListener listener) {
  std::lock_guard lock(_impl->listenerMutex);
  const ListenerId id = _impl->nextListener++;
  _impl->listeners.push_back({id, std::move(listener)});
  return id;
}

void PhInputServer::removeGamepadListener(ListenerId id) {
  {
    std::lock_guard lock(_impl->listenerMutex);
    std::erase_if(_impl->listeners,
                  [id](const Impl::Listener &l) { return l.id == id; });
  }
  // A listener that removes itself (or another) from inside a call is already
  // past the copy it was called from.
  if (!tlsDispatching) {
    std::lock_guard wait(_impl->dispatchMutex);
  }
}

void PhInputServer::wantGamepadMotion(uint32_t pad, bool want) {
  std::lock_guard lock(_impl->mutex);
  if (Impl::Pad *found = _impl->findPad(pad))
    found->motionWants = std::max(0, found->motionWants + (want ? 1 : -1));
}

void PhInputServer::setGamepadRumble(uint32_t pad, float low, float high) {
  std::lock_guard lock(_impl->mutex);
  Impl::Pad *found = _impl->findPad(pad);
  if (!found)
    return;
  low = std::clamp(low, 0.0f, 1.0f);
  high = std::clamp(high, 0.0f, 1.0f);
  if (found->rumble[0] == low && found->rumble[1] == high)
    return;
  found->rumble[0] = low;
  found->rumble[1] = high;
  found->rumbleDirty = true;
}

void PhInputServer::setGamepadLight(uint32_t pad, float red, float green,
                                    float blue) {
  std::lock_guard lock(_impl->mutex);
  Impl::Pad *found = _impl->findPad(pad);
  if (!found)
    return;
  const float rgb[3] = {std::clamp(red, 0.0f, 1.0f),
                        std::clamp(green, 0.0f, 1.0f),
                        std::clamp(blue, 0.0f, 1.0f)};
  if (std::equal(rgb, rgb + 3, found->light))
    return;
  std::copy(rgb, rgb + 3, found->light);
  found->lightDirty = true;
}

uint32_t PhInputServer::connectVirtualGamepad(const std::string &name) {
  std::lock_guard lock(_impl->mutex);
  const uint32_t id = kVirtualPadBit | _impl->nextVirtual++;
  Impl::VirtualCommand command{PhGamepadEvent::Kind::Connected, id};
  command.name = name.empty() ? "Virtual Gamepad" : name;
  _impl->virtualCommands.push_back(std::move(command));
  PhEngine::instance().wake();
  return id;
}

void PhInputServer::disconnectVirtualGamepad(uint32_t pad) {
  std::lock_guard lock(_impl->mutex);
  _impl->virtualCommands.push_back({PhGamepadEvent::Kind::Disconnected, pad});
  PhEngine::instance().wake();
}

void PhInputServer::submitVirtualGamepad(
    uint32_t pad, const std::array<float, kPhGamepadAxisCount> &axes,
    uint64_t buttons) {
  std::lock_guard lock(_impl->mutex);
  Impl::VirtualCommand command{PhGamepadEvent::Kind::State, pad};
  command.axes = axes;
  command.buttons = buttons;
  _impl->virtualCommands.push_back(std::move(command));
  PhEngine::instance().wake();
}

void PhInputServer::submitVirtualGamepadReading(uint32_t pad,
                                                const std::vector<double> &axes,
                                                uint64_t buttons) {
  std::array<float, kPhGamepadAxisCount> all{};
  for (size_t i = 0; i < all.size() && i < axes.size(); ++i)
    all[i] = static_cast<float>(axes[i]);
  submitVirtualGamepad(pad, all, buttons);
}

void PhInputServer::submitVirtualGamepadMotion(uint32_t pad,
                                               const PhVector3f &accel,
                                               const PhVector3f &gyro) {
  std::lock_guard lock(_impl->mutex);
  Impl::VirtualCommand command{PhGamepadEvent::Kind::Motion, pad};
  command.accel = accel;
  command.gyro = gyro;
  _impl->virtualCommands.push_back(std::move(command));
  PhEngine::instance().wake();
}

PH_REGISTRATION {
  PhType<PhGamepadInfo>("GamepadInfo")
      .module("Input")
      .constructor<>()
      .property("id", &PhGamepadInfo::id)
      .property("name", &PhGamepadInfo::name)
      .property("type", &PhGamepadInfo::type)
      .property("hasMotion", &PhGamepadInfo::hasMotion)
      .property("hasRumble", &PhGamepadInfo::hasRumble)
      .property("hasLight", &PhGamepadInfo::hasLight)
      .property("isVirtual", &PhGamepadInfo::isVirtual);

  PhType<PhInputSettings>("InputSettings")
      .module("Input")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Devices")
      .property("globalInput", &PhInputSettings::globalInput)
      .meta(PhMeta::LocalOnly)
      .meta(PhMeta::Description,
            "Read keys and pointers from the whole system, whichever "
            "application is in front: what the System scope of the Keyboard "
            "and Mouse nodes listens to. Everything typed on this machine "
            "reaches the engine while it is on, passwords in other programs "
            "included. Linux reads /dev/input, which needs the 'input' group; "
            "Windows needs nothing; macOS asks for the Input Monitoring "
            "permission (System Settings, Privacy & Security).")
      .property("grabDevices", &PhInputSettings::grabDevices)
      .meta(PhMeta::LocalOnly)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .meta(PhMeta::Description,
            "Devices taken away from every other program while global input "
            "runs (names as InputServer.globalInputDevices lists them). A "
            "grabbed keyboard types into nothing else. Linux only.")
      .method("deviceOptions", &PhInputSettings::deviceOptions)
      .meta(PhMeta::ReadOnly);

  // Keys and pointers are Internal: a script reads them, a remote caller
  // cannot -- with global input on they are whatever is typed on the machine.
  PhType<PhInputServer>("InputServer")
      .module("Input")
      .base<PhSubsystem>()
      .method("isKeyDown", &PhInputServer::isKeyDown)
      .params({"key", "scope"})
      .meta(PhMeta::Internal)
      .method("isMouseButtonDown", &PhInputServer::isMouseButtonDown)
      .params({"button", "scope"})
      .meta(PhMeta::Internal)
      .method("isGlobalInputActive", &PhInputServer::isGlobalInputActive)
      .meta(PhMeta::ReadOnly)
      .method("globalInputStatus", &PhInputServer::globalInputStatus)
      .meta(PhMeta::ReadOnly)
      .method("globalInputDevices", &PhInputServer::globalInputDevices)
      .meta(PhMeta::ReadOnly)
      .method("gamepads", &PhInputServer::gamepads)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Connected gamepads, in the order they were connected. An id "
            "lasts one connection.")
      .method("getGamepadAxis", &PhInputServer::getGamepadAxis)
      .params({"pad", "axis"})
      .meta(PhMeta::ReadOnly)
      .method("isGamepadButtonDown", &PhInputServer::isGamepadButtonDown)
      .params({"pad", "button"})
      .meta(PhMeta::ReadOnly)
      .method("gamepadOptions", &PhInputServer::gamepadOptions)
      .meta(PhMeta::ReadOnly)
      .method("connectVirtualGamepad", &PhInputServer::connectVirtualGamepad)
      .params({"name"})
      .meta(PhMeta::Description,
            "A gamepad that is not hardware, fed by submitVirtualGamepad: "
            "for driving a graph without a pad in hand. Returns its id.")
      .method("disconnectVirtualGamepad",
              &PhInputServer::disconnectVirtualGamepad)
      .params({"pad"})
      .method("submitVirtualGamepadReading",
              &PhInputServer::submitVirtualGamepadReading)
      .params({"pad", "axes", "buttons"})
      .meta(PhMeta::Description,
            "What a virtual pad reads now: its axes in GamepadAxis order "
            "(sticks -1..1, +y up; triggers 0..1; missing ones at rest) and "
            "the buttons down, one bit per GamepadButton value.")
      .method("setGamepadRumble", &PhInputServer::setGamepadRumble)
      .params({"pad", "low", "high"});
}
