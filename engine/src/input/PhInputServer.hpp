#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "input/PhInput.hpp"
#include "input/PhTextInput.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

union SDL_Event;

// One edge of a key, kept so a reader slower than the keyboard -- a graph
// stepping at 30 Hz, a quick tap -- still sees each one.
struct PhKeyRecord {
  enum class Action : uint8_t { Press, Release, Repeat };

  uint64_t sequence = 0; // 1, 2, 3 ... (keyCursor() is the newest)
  PhKey key = PhKey::None;
  Action action = Action::Press;
  // The scopes whose state it changed, one bit per PhInputScope
  // (phInputScopeBit). A consumer counts it only when its scope is among them,
  // so it never sees a release without the press before it.
  uint8_t scopes = 0;
  // The keyboard it came from (getInputDeviceName), for System input; 0 when
  // the source does not say.
  uint16_t device = 0;
  int64_t timeNs = 0;
};

// One thing a pointer did.
struct PhPointerRecord {
  enum class Kind : uint8_t { Move, Press, Release, Wheel };

  uint64_t sequence = 0;
  Kind kind = Kind::Move;
  PhMouseButton button = PhMouseButton::Left; // Press / Release
  // Where it is, when the source knows (hasPosition): in the surface's pixels
  // for View input (the view or output window it is over, origin top left),
  // on the desktop for Application and System input.
  bool hasPosition = false;
  float x = 0.0f;
  float y = 0.0f;
  // How far it moved (Move) or the wheel turned (Wheel, notches; +y away
  // from the user).
  float dx = 0.0f;
  float dy = 0.0f;
  uint8_t scopes = 0;
  uint16_t device = 0;
  // Which finger on a touch screen, counted from 1 up to what is down at once;
  // 0 for a mouse. The first is what a mouse would be to whoever knows of one
  // pointer: its press is the left button's.
  uint16_t finger = 0;
  // Release: the system took it for something of its own (a gesture), and
  // nothing was meant by it.
  bool canceled = false;
  // Which surface, for View input (getInputSurfaceName); 0 otherwise.
  uint32_t surface = 0;
  // The engine's own window it is on; 0 for none of them.
  uint32_t window = 0;
  int64_t timeNs = 0;
};

inline constexpr uint8_t phInputScopeBit(PhInputScope scope) {
  return static_cast<uint8_t>(1u << static_cast<unsigned>(scope));
}

// A connected gamepad, as gamepads() lists them.
struct PhGamepadInfo {
  // This connection: a pad unplugged and plugged back in gets a new one. Not
  // for storing -- a gamepad asset names a pad by name and order instead.
  uint32_t id = 0;
  std::string name;
  std::string type; // "ps4", "xbox360", ... as SDL names it; "virtual"
  bool hasMotion = false;
  bool hasRumble = false;
  bool hasLight = false;
  bool isVirtual = false;
};

// What a gamepad listener is told, always on the thread that calls update().
struct PhGamepadEvent {
  enum class Kind : uint8_t { Connected, Disconnected, State, Motion };

  Kind kind = Kind::State;
  uint32_t pad = 0;
  int64_t timeNs = 0;
  // Connected, State: the pad's whole state after the change, raw (no dead
  // zone). Sticks -1..1 with +y up, triggers 0..1.
  std::array<float, kPhGamepadAxisCount> axes{};
  uint64_t buttons = 0; // phGamepadBit per button down
  // Motion: in the pad's frame as SDL gives it (held in front of you: x
  // right, y up, z towards you), m/s^2 with gravity and rad/s.
  PhVector3f accel = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f gyro = PhVector3f(0.0f, 0.0f, 0.0f);
  bool hasAccel = false;
  bool hasGyro = false;
};

// Where input arrives and what it currently is: keys, pointers and gamepads,
// from whichever source has them -- SDL (gamepads; key and mouse events on
// the engine's own windows), the editor (its views and windows, through the
// submit calls), the operating system (global input, PhGlobalInput), or a
// script or test (virtual gamepads, the submit calls).
//
// State is kept, not broadcast: a graph node, a script or a component asks
// when it steps, from whatever thread that is. The edges in between are kept
// as numbered records, so a reader asks for everything since the last number
// it saw (keyRecordsSince) and misses none.
//
// Gamepads belong to the thread that calls update() (the main thread): SDL
// reads them there, and listeners (PhGamepadResource) are told there.
// Everything else is safe from any thread.
class PH_API PhInputServer : public PhSubsystem {
public:
  using ListenerId = uint64_t;
  using GamepadListener = std::function<void(const PhGamepadEvent &)>;

  PhInputServer();
  ~PhInputServer() override;

  bool initialize() override;
  void finalize() override;

  // Read SDL's events and tell the gamepad listeners what changed. Called by
  // PhEngine::update(); a test calls it by hand.
  void update();
  // One SDL event, as update() handles each it reads. SDL is linked
  // statically, so a caller with an SDL of its own (a test on Windows) cannot
  // push into the engine's queue.
  void handleSdlEvent(const SDL_Event &event);

  // ── Keys ───────────────────────────────────────────────────────────────
  // A key went down (or repeated) or up at `scope`. `device` names the
  // keyboard, where the source can tell them apart.
  void submitKey(PhInputScope scope, PhKey key, PhKeyRecord::Action action,
                 std::string_view device = {});
  // Every key still down at `scope` goes up: the source lost sight of the
  // keyboard (focus left the view, the application went to the background)
  // and will not see their releases. Application includes View.
  void releaseKeys(PhInputScope scope);

  bool isKeyDown(PhKey key, PhInputScope scope) const;
  std::vector<PhKey> getKeysDown(PhInputScope scope) const;
  // The newest record's sequence; 0 before the first.
  uint64_t keyCursor() const;
  // Every kept record after `cursor`, oldest first. The last 1024 are kept.
  std::vector<PhKeyRecord> keyRecordsSince(uint64_t cursor) const;

  // ── Pointers ───────────────────────────────────────────────────────────
  // What a pointer did at `scope`; the record's sequence and scopes are
  // filled in here. `surface` names the view it is over, for View input.
  void submitPointer(PhInputScope scope, PhPointerRecord record,
                     std::string_view surface = {},
                     std::string_view device = {});
  // Every button still down at `scope` goes up, as releaseKeys().
  void releasePointer(PhInputScope scope);

  bool isMouseButtonDown(PhMouseButton button, PhInputScope scope) const;
  uint64_t pointerCursor() const;
  std::vector<PhPointerRecord> pointerRecordsSince(uint64_t cursor) const;

  // ── Text ───────────────────────────────────────────────────────────────
  // Takes what is typed at one of the engine's own windows as text, by the
  // keyboard's layout and the machine's input method, until stopText() or the
  // window loses the keyboard. What is pressed meanwhile is no key of a graph
  // or a script. Main thread, as all of these.
  void startText(uint32_t window);
  void stopText();
  // The window it is taken at; 0 for none.
  uint32_t textWindow() const;
  // Where on the window it is written, in its logical pixels: the input method
  // shows its choices beside it.
  void setTextArea(float x, float y, float width, float height);
  // What was typed since the last call.
  std::vector<PhTextInput> takeText();
  void setClipboardText(const std::string &text);

  // Names a record's device / surface number stands for; "" for 0.
  std::string getInputDeviceName(uint16_t device) const;
  std::string getInputSurfaceName(uint32_t surface) const;

  // ── Global input ───────────────────────────────────────────────────────
  // Whether System input is read from the operating system now
  // (PhInputSettings::globalInput, and a backend that could start). While it
  // is not, System is the same as Application.
  bool isGlobalInputActive() const;
  // Why it is not, for whoever shows the setting. Empty when it is, or when
  // it was not asked for.
  std::string globalInputStatus() const;
  // The keyboards and pointers global input reads, by name.
  std::vector<std::string> globalInputDevices() const;
  // Settings changed: start, stop or re-grab.
  void applySettings();

  // ── Gamepads ───────────────────────────────────────────────────────────
  // Connected pads, in the order they were connected.
  std::vector<PhGamepadInfo> gamepads() const;
  // Any connected: their state is polled, and goes quiet unless it is.
  bool hasGamepads() const;
  float getGamepadAxis(uint32_t pad, PhGamepadAxis axis) const;
  bool isGamepadButtonDown(uint32_t pad, PhGamepadButton button) const;
  // Names of the connected pads, one per line (PhMeta::OptionsMethod).
  std::string gamepadOptions() const;

  // Told, on the update() thread, of every pad that connects or disconnects,
  // its state as it changes, and its motion while someone wants it. A new
  // listener is told of the pads already connected at the next update().
  ListenerId addGamepadListener(GamepadListener listener);
  // Returns once the listener is not running, and will not run again.
  void removeGamepadListener(ListenerId id);

  // Keep the pad's motion sensors on (counted: each call to want must be
  // matched by one to stop wanting). Off by default -- they report hundreds
  // of times a second.
  void wantGamepadMotion(uint32_t pad, bool want);
  // 0..1 each; held until changed (renewed as SDL's rumble times out).
  void setGamepadRumble(uint32_t pad, float low, float high);
  void setGamepadLight(uint32_t pad, float red, float green, float blue);

  // A pad that is not hardware: a test's, or one fed from the network. Told
  // to listeners at the next update(), the same as one SDL found.
  uint32_t connectVirtualGamepad(const std::string &name);
  void disconnectVirtualGamepad(uint32_t pad);
  void submitVirtualGamepad(uint32_t pad,
                            const std::array<float, kPhGamepadAxisCount> &axes,
                            uint64_t buttons);
  void submitVirtualGamepadMotion(uint32_t pad, const PhVector3f &accel,
                                  const PhVector3f &gyro);
  // The same for a script or an MCP client: the axes in PhGamepadAxis order
  // (missing ones at rest), the buttons as phGamepadBit flags.
  void submitVirtualGamepadReading(uint32_t pad,
                                   const std::vector<double> &axes,
                                   uint64_t buttons);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
