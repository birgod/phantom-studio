#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

// A physical key: where it sits on the keyboard, not what it types. WASD is
// the same four keys on an AZERTY board, and a key held in a graph stays the
// same key whatever layout the machine is set to.
//
// The values are USB HID usages (page 7), which is also what SDL_Scancode is,
// so an SDL scancode converts by a cast; every other source (evdev, Windows
// scan codes, macOS key codes, Qt) goes through one table each in
// PhKeyTables. The names are those of the W3C UI Events KeyboardEvent.code.
enum class PhKey : uint16_t {
  None = 0,
  A = 4,
  B,
  C,
  D,
  E,
  F,
  G,
  H,
  I,
  J,
  K,
  L,
  M,
  N,
  O,
  P,
  Q,
  R,
  S,
  T,
  U,
  V,
  W,
  X,
  Y,
  Z,
  Digit1 = 30,
  Digit2,
  Digit3,
  Digit4,
  Digit5,
  Digit6,
  Digit7,
  Digit8,
  Digit9,
  Digit0,
  Enter = 40,
  Escape = 41,
  Backspace = 42,
  Tab = 43,
  Space = 44,
  Minus = 45,
  Equal = 46,
  BracketLeft = 47,
  BracketRight = 48,
  Backslash = 49,
  Semicolon = 51,
  Quote = 52,
  Backquote = 53, // also Zenkaku/Hankaku on a JIS board
  Comma = 54,
  Period = 55,
  Slash = 56,
  CapsLock = 57,
  F1 = 58,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10,
  F11,
  F12,
  PrintScreen = 70,
  ScrollLock = 71,
  Pause = 72,
  Insert = 73,
  Home = 74,
  PageUp = 75,
  Delete = 76,
  End = 77,
  PageDown = 78,
  ArrowRight = 79,
  ArrowLeft = 80,
  ArrowDown = 81,
  ArrowUp = 82,
  NumLock = 83,
  NumpadDivide = 84,
  NumpadMultiply = 85,
  NumpadSubtract = 86,
  NumpadAdd = 87,
  NumpadEnter = 88,
  Numpad1 = 89,
  Numpad2,
  Numpad3,
  Numpad4,
  Numpad5,
  Numpad6,
  Numpad7,
  Numpad8,
  Numpad9,
  Numpad0,
  NumpadDecimal = 99,
  IntlBackslash = 100,
  ContextMenu = 101,
  NumpadEqual = 103,
  F13 = 104,
  F14,
  F15,
  F16,
  F17,
  F18,
  F19,
  F20,
  F21,
  F22,
  F23,
  F24,
  Help = 117,
  AudioVolumeMute = 127,
  AudioVolumeUp = 128,
  AudioVolumeDown = 129,
  NumpadComma = 133,
  IntlRo = 135,
  KanaMode = 136, // Katakana/Hiragana
  IntlYen = 137,
  Convert = 138,    // Henkan
  NonConvert = 139, // Muhenkan
  Lang1 = 144,      // Hangul/English; the Mac JIS "Kana" key
  Lang2 = 145,      // Hanja; the Mac JIS "Eisu" key
  ControlLeft = 224,
  ShiftLeft = 225,
  AltLeft = 226,
  MetaLeft = 227,
  ControlRight = 228,
  ShiftRight = 229,
  AltRight = 230,
  MetaRight = 231,
  MediaTrackNext = 267,
  MediaTrackPrevious = 268,
  MediaStop = 269,
  MediaPlayPause = 271,
};

// One past the largest PhKey value: the size of a table indexed by key.
inline constexpr size_t kPhKeyCount = 272;

// The W3C name ("KeyA" is spelled "A" here, as in the enum), "" for None and
// for a value that names no key.
PH_API std::string_view phKeyName(PhKey key);
// The key a name means: the enum's spelling, case-insensitive. None when it
// names no key.
PH_API PhKey phKeyFromName(std::string_view name);

// ── Native codes → PhKey ────────────────────────────────────────────────────
// None for a code that is no key we know.

// Linux evdev KEY_* codes (also what Qt on X11 and Wayland reports as its
// native scan code, plus 8).
PH_API PhKey phKeyFromEvdev(uint32_t code);
// Windows set-1 scan codes, 0x100 set for the E0-prefixed ones -- the form
// a key message has them in and Qt passes as nativeScanCode.
PH_API PhKey phKeyFromWindowsScanCode(uint32_t code);
// The same codes as Raw Input reports them (RAWKEYBOARD's MakeCode, its two
// prefix flags and VKey): what the keyboard sent, where a key message has Num
// Lock and Pause the other way round and one code for each key.
PH_API PhKey phKeyFromRawInput(uint32_t makeCode, bool e0, bool e1,
                               uint32_t virtualKey);
// macOS virtual key codes (kVK_*), which Qt passes as nativeVirtualKey.
PH_API PhKey phKeyFromMacKeyCode(uint32_t code);

// Who a key or a pointer event reached: how far from the scene the person was
// looking when they pressed it. Each is the one before plus more:
//   View         a view showing a scene that has taken the input over (a
//                captured editor viewport, an output window)
//   Application  any of the application's windows with focus, unless the
//                key went into a text field
//   System       anywhere on the machine, the application in front or not
//                (needs global input, see PhInputSettings)
enum class PhInputScope : uint8_t {
  View,
  Application,
  System,
};

enum class PhMouseButton : uint8_t {
  Left,
  Right,
  Middle,
  Back,
  Forward,
};

// The buttons of a gamepad, by place rather than by label: South is A on an
// Xbox pad and Cross on a PlayStation one. The values are SDL's
// SDL_GamepadButton, so they cast; the two triggers follow as buttons of
// their own, pressed past half way.
enum class PhGamepadButton : uint8_t {
  South,
  East,
  West,
  North,
  Back,
  Guide,
  Start,
  LeftStick,
  RightStick,
  LeftShoulder,
  RightShoulder,
  DpadUp,
  DpadDown,
  DpadLeft,
  DpadRight,
  Misc1,
  RightPaddle1,
  LeftPaddle1,
  RightPaddle2,
  LeftPaddle2,
  Touchpad,
  LeftTrigger = 32,
  RightTrigger = 33,
};

// A gamepad's analog inputs. Sticks are -1..1 with +x right and +y up (SDL's
// y points down; it is turned once, where pads are read), triggers 0..1.
enum class PhGamepadAxis : uint8_t {
  LeftX,
  LeftY,
  RightX,
  RightY,
  LeftTrigger,
  RightTrigger,
};

inline constexpr size_t kPhGamepadAxisCount = 6;

inline constexpr uint64_t phGamepadBit(PhGamepadButton button) {
  return uint64_t{1} << static_cast<unsigned>(button);
}
