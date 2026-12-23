#include "input/PhInput.hpp"

#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace {

using K = PhKey;

// Every key and its name, once: the enum registration, phKeyName and
// phKeyFromName all read this.
constexpr std::pair<PhKey, const char *> kKeyNames[] = {
    {K::A, "A"},
    {K::B, "B"},
    {K::C, "C"},
    {K::D, "D"},
    {K::E, "E"},
    {K::F, "F"},
    {K::G, "G"},
    {K::H, "H"},
    {K::I, "I"},
    {K::J, "J"},
    {K::K, "K"},
    {K::L, "L"},
    {K::M, "M"},
    {K::N, "N"},
    {K::O, "O"},
    {K::P, "P"},
    {K::Q, "Q"},
    {K::R, "R"},
    {K::S, "S"},
    {K::T, "T"},
    {K::U, "U"},
    {K::V, "V"},
    {K::W, "W"},
    {K::X, "X"},
    {K::Y, "Y"},
    {K::Z, "Z"},
    {K::Digit1, "Digit1"},
    {K::Digit2, "Digit2"},
    {K::Digit3, "Digit3"},
    {K::Digit4, "Digit4"},
    {K::Digit5, "Digit5"},
    {K::Digit6, "Digit6"},
    {K::Digit7, "Digit7"},
    {K::Digit8, "Digit8"},
    {K::Digit9, "Digit9"},
    {K::Digit0, "Digit0"},
    {K::Enter, "Enter"},
    {K::Escape, "Escape"},
    {K::Backspace, "Backspace"},
    {K::Tab, "Tab"},
    {K::Space, "Space"},
    {K::Minus, "Minus"},
    {K::Equal, "Equal"},
    {K::BracketLeft, "BracketLeft"},
    {K::BracketRight, "BracketRight"},
    {K::Backslash, "Backslash"},
    {K::Semicolon, "Semicolon"},
    {K::Quote, "Quote"},
    {K::Backquote, "Backquote"},
    {K::Comma, "Comma"},
    {K::Period, "Period"},
    {K::Slash, "Slash"},
    {K::CapsLock, "CapsLock"},
    {K::F1, "F1"},
    {K::F2, "F2"},
    {K::F3, "F3"},
    {K::F4, "F4"},
    {K::F5, "F5"},
    {K::F6, "F6"},
    {K::F7, "F7"},
    {K::F8, "F8"},
    {K::F9, "F9"},
    {K::F10, "F10"},
    {K::F11, "F11"},
    {K::F12, "F12"},
    {K::PrintScreen, "PrintScreen"},
    {K::ScrollLock, "ScrollLock"},
    {K::Pause, "Pause"},
    {K::Insert, "Insert"},
    {K::Home, "Home"},
    {K::PageUp, "PageUp"},
    {K::Delete, "Delete"},
    {K::End, "End"},
    {K::PageDown, "PageDown"},
    {K::ArrowRight, "ArrowRight"},
    {K::ArrowLeft, "ArrowLeft"},
    {K::ArrowDown, "ArrowDown"},
    {K::ArrowUp, "ArrowUp"},
    {K::NumLock, "NumLock"},
    {K::NumpadDivide, "NumpadDivide"},
    {K::NumpadMultiply, "NumpadMultiply"},
    {K::NumpadSubtract, "NumpadSubtract"},
    {K::NumpadAdd, "NumpadAdd"},
    {K::NumpadEnter, "NumpadEnter"},
    {K::Numpad1, "Numpad1"},
    {K::Numpad2, "Numpad2"},
    {K::Numpad3, "Numpad3"},
    {K::Numpad4, "Numpad4"},
    {K::Numpad5, "Numpad5"},
    {K::Numpad6, "Numpad6"},
    {K::Numpad7, "Numpad7"},
    {K::Numpad8, "Numpad8"},
    {K::Numpad9, "Numpad9"},
    {K::Numpad0, "Numpad0"},
    {K::NumpadDecimal, "NumpadDecimal"},
    {K::IntlBackslash, "IntlBackslash"},
    {K::ContextMenu, "ContextMenu"},
    {K::NumpadEqual, "NumpadEqual"},
    {K::F13, "F13"},
    {K::F14, "F14"},
    {K::F15, "F15"},
    {K::F16, "F16"},
    {K::F17, "F17"},
    {K::F18, "F18"},
    {K::F19, "F19"},
    {K::F20, "F20"},
    {K::F21, "F21"},
    {K::F22, "F22"},
    {K::F23, "F23"},
    {K::F24, "F24"},
    {K::Help, "Help"},
    {K::AudioVolumeMute, "AudioVolumeMute"},
    {K::AudioVolumeUp, "AudioVolumeUp"},
    {K::AudioVolumeDown, "AudioVolumeDown"},
    {K::NumpadComma, "NumpadComma"},
    {K::IntlRo, "IntlRo"},
    {K::KanaMode, "KanaMode"},
    {K::IntlYen, "IntlYen"},
    {K::Convert, "Convert"},
    {K::NonConvert, "NonConvert"},
    {K::Lang1, "Lang1"},
    {K::Lang2, "Lang2"},
    {K::ControlLeft, "ControlLeft"},
    {K::ShiftLeft, "ShiftLeft"},
    {K::AltLeft, "AltLeft"},
    {K::MetaLeft, "MetaLeft"},
    {K::ControlRight, "ControlRight"},
    {K::ShiftRight, "ShiftRight"},
    {K::AltRight, "AltRight"},
    {K::MetaRight, "MetaRight"},
    {K::MediaTrackNext, "MediaTrackNext"},
    {K::MediaTrackPrevious, "MediaTrackPrevious"},
    {K::MediaStop, "MediaStop"},
    {K::MediaPlayPause, "MediaPlayPause"},
};

// Linux input-event-codes.h, KEY_* -> PhKey.
constexpr std::pair<uint16_t, PhKey> kEvdev[] = {
    {1, K::Escape},
    {2, K::Digit1},
    {3, K::Digit2},
    {4, K::Digit3},
    {5, K::Digit4},
    {6, K::Digit5},
    {7, K::Digit6},
    {8, K::Digit7},
    {9, K::Digit8},
    {10, K::Digit9},
    {11, K::Digit0},
    {12, K::Minus},
    {13, K::Equal},
    {14, K::Backspace},
    {15, K::Tab},
    {16, K::Q},
    {17, K::W},
    {18, K::E},
    {19, K::R},
    {20, K::T},
    {21, K::Y},
    {22, K::U},
    {23, K::I},
    {24, K::O},
    {25, K::P},
    {26, K::BracketLeft},
    {27, K::BracketRight},
    {28, K::Enter},
    {29, K::ControlLeft},
    {30, K::A},
    {31, K::S},
    {32, K::D},
    {33, K::F},
    {34, K::G},
    {35, K::H},
    {36, K::J},
    {37, K::K},
    {38, K::L},
    {39, K::Semicolon},
    {40, K::Quote},
    {41, K::Backquote},
    {42, K::ShiftLeft},
    {43, K::Backslash},
    {44, K::Z},
    {45, K::X},
    {46, K::C},
    {47, K::V},
    {48, K::B},
    {49, K::N},
    {50, K::M},
    {51, K::Comma},
    {52, K::Period},
    {53, K::Slash},
    {54, K::ShiftRight},
    {55, K::NumpadMultiply},
    {56, K::AltLeft},
    {57, K::Space},
    {58, K::CapsLock},
    {59, K::F1},
    {60, K::F2},
    {61, K::F3},
    {62, K::F4},
    {63, K::F5},
    {64, K::F6},
    {65, K::F7},
    {66, K::F8},
    {67, K::F9},
    {68, K::F10},
    {69, K::NumLock},
    {70, K::ScrollLock},
    {71, K::Numpad7},
    {72, K::Numpad8},
    {73, K::Numpad9},
    {74, K::NumpadSubtract},
    {75, K::Numpad4},
    {76, K::Numpad5},
    {77, K::Numpad6},
    {78, K::NumpadAdd},
    {79, K::Numpad1},
    {80, K::Numpad2},
    {81, K::Numpad3},
    {82, K::Numpad0},
    {83, K::NumpadDecimal},
    {85, K::Backquote},
    {86, K::IntlBackslash},
    {87, K::F11},
    {88, K::F12},
    {89, K::IntlRo},
    {90, K::KanaMode},
    {91, K::KanaMode},
    {92, K::Convert},
    {93, K::KanaMode},
    {94, K::NonConvert},
    {95, K::NumpadComma},
    {96, K::NumpadEnter},
    {97, K::ControlRight},
    {98, K::NumpadDivide},
    {99, K::PrintScreen},
    {100, K::AltRight},
    {102, K::Home},
    {103, K::ArrowUp},
    {104, K::PageUp},
    {105, K::ArrowLeft},
    {106, K::ArrowRight},
    {107, K::End},
    {108, K::ArrowDown},
    {109, K::PageDown},
    {110, K::Insert},
    {111, K::Delete},
    {113, K::AudioVolumeMute},
    {114, K::AudioVolumeDown},
    {115, K::AudioVolumeUp},
    {117, K::NumpadEqual},
    {119, K::Pause},
    {121, K::NumpadComma},
    {122, K::Lang1},
    {123, K::Lang2},
    {124, K::IntlYen},
    {125, K::MetaLeft},
    {126, K::MetaRight},
    {127, K::ContextMenu},
    {138, K::Help},
    {139, K::ContextMenu},
    {163, K::MediaTrackNext},
    {164, K::MediaPlayPause},
    {165, K::MediaTrackPrevious},
    {166, K::MediaStop},
    {183, K::F13},
    {184, K::F14},
    {185, K::F15},
    {186, K::F16},
    {187, K::F17},
    {188, K::F18},
    {189, K::F19},
    {190, K::F20},
    {191, K::F21},
    {192, K::F22},
    {193, K::F23},
    {194, K::F24},
};

// Windows set-1 scan codes; 0x1xx are the E0-prefixed (extended) ones.
constexpr std::pair<uint16_t, PhKey> kWindows[] = {
    {0x01, K::Escape},
    {0x02, K::Digit1},
    {0x03, K::Digit2},
    {0x04, K::Digit3},
    {0x05, K::Digit4},
    {0x06, K::Digit5},
    {0x07, K::Digit6},
    {0x08, K::Digit7},
    {0x09, K::Digit8},
    {0x0A, K::Digit9},
    {0x0B, K::Digit0},
    {0x0C, K::Minus},
    {0x0D, K::Equal},
    {0x0E, K::Backspace},
    {0x0F, K::Tab},
    {0x10, K::Q},
    {0x11, K::W},
    {0x12, K::E},
    {0x13, K::R},
    {0x14, K::T},
    {0x15, K::Y},
    {0x16, K::U},
    {0x17, K::I},
    {0x18, K::O},
    {0x19, K::P},
    {0x1A, K::BracketLeft},
    {0x1B, K::BracketRight},
    {0x1C, K::Enter},
    {0x1D, K::ControlLeft},
    {0x1E, K::A},
    {0x1F, K::S},
    {0x20, K::D},
    {0x21, K::F},
    {0x22, K::G},
    {0x23, K::H},
    {0x24, K::J},
    {0x25, K::K},
    {0x26, K::L},
    {0x27, K::Semicolon},
    {0x28, K::Quote},
    {0x29, K::Backquote},
    {0x2A, K::ShiftLeft},
    {0x2B, K::Backslash},
    {0x2C, K::Z},
    {0x2D, K::X},
    {0x2E, K::C},
    {0x2F, K::V},
    {0x30, K::B},
    {0x31, K::N},
    {0x32, K::M},
    {0x33, K::Comma},
    {0x34, K::Period},
    {0x35, K::Slash},
    {0x36, K::ShiftRight},
    {0x37, K::NumpadMultiply},
    {0x38, K::AltLeft},
    {0x39, K::Space},
    {0x3A, K::CapsLock},
    {0x3B, K::F1},
    {0x3C, K::F2},
    {0x3D, K::F3},
    {0x3E, K::F4},
    {0x3F, K::F5},
    {0x40, K::F6},
    {0x41, K::F7},
    {0x42, K::F8},
    {0x43, K::F9},
    {0x44, K::F10},
    {0x45, K::Pause},
    {0x46, K::ScrollLock},
    {0x47, K::Numpad7},
    {0x48, K::Numpad8},
    {0x49, K::Numpad9},
    {0x4A, K::NumpadSubtract},
    {0x4B, K::Numpad4},
    {0x4C, K::Numpad5},
    {0x4D, K::Numpad6},
    {0x4E, K::NumpadAdd},
    {0x4F, K::Numpad1},
    {0x50, K::Numpad2},
    {0x51, K::Numpad3},
    {0x52, K::Numpad0},
    {0x53, K::NumpadDecimal},
    {0x56, K::IntlBackslash},
    {0x57, K::F11},
    {0x58, K::F12},
    {0x59, K::NumpadEqual},
    {0x64, K::F13},
    {0x65, K::F14},
    {0x66, K::F15},
    {0x67, K::F16},
    {0x68, K::F17},
    {0x69, K::F18},
    {0x6A, K::F19},
    {0x6B, K::F20},
    {0x6C, K::F21},
    {0x6D, K::F22},
    {0x6E, K::F23},
    {0x70, K::KanaMode},
    {0x73, K::IntlRo},
    {0x76, K::F24},
    {0x79, K::Convert},
    {0x7B, K::NonConvert},
    {0x7D, K::IntlYen},
    {0x7E, K::NumpadComma},
    {0xF1, K::Lang2},
    {0xF2, K::Lang1},
    {0x110, K::MediaTrackPrevious},
    {0x119, K::MediaTrackNext},
    {0x11C, K::NumpadEnter},
    {0x11D, K::ControlRight},
    {0x120, K::AudioVolumeMute},
    {0x122, K::MediaPlayPause},
    {0x124, K::MediaStop},
    {0x12E, K::AudioVolumeDown},
    {0x130, K::AudioVolumeUp},
    {0x135, K::NumpadDivide},
    {0x137, K::PrintScreen},
    {0x138, K::AltRight},
    {0x145, K::NumLock},
    {0x147, K::Home},
    {0x148, K::ArrowUp},
    {0x149, K::PageUp},
    {0x14B, K::ArrowLeft},
    {0x14D, K::ArrowRight},
    {0x14F, K::End},
    {0x150, K::ArrowDown},
    {0x151, K::PageDown},
    {0x152, K::Insert},
    {0x153, K::Delete},
    {0x15B, K::MetaLeft},
    {0x15C, K::MetaRight},
    {0x15D, K::ContextMenu},
};

// macOS Carbon kVK_* codes.
constexpr std::pair<uint16_t, PhKey> kMac[] = {
    {0x00, K::A},
    {0x01, K::S},
    {0x02, K::D},
    {0x03, K::F},
    {0x04, K::H},
    {0x05, K::G},
    {0x06, K::Z},
    {0x07, K::X},
    {0x08, K::C},
    {0x09, K::V},
    {0x0A, K::IntlBackslash},
    {0x0B, K::B},
    {0x0C, K::Q},
    {0x0D, K::W},
    {0x0E, K::E},
    {0x0F, K::R},
    {0x10, K::Y},
    {0x11, K::T},
    {0x12, K::Digit1},
    {0x13, K::Digit2},
    {0x14, K::Digit3},
    {0x15, K::Digit4},
    {0x16, K::Digit6},
    {0x17, K::Digit5},
    {0x18, K::Equal},
    {0x19, K::Digit9},
    {0x1A, K::Digit7},
    {0x1B, K::Minus},
    {0x1C, K::Digit8},
    {0x1D, K::Digit0},
    {0x1E, K::BracketRight},
    {0x1F, K::O},
    {0x20, K::U},
    {0x21, K::BracketLeft},
    {0x22, K::I},
    {0x23, K::P},
    {0x24, K::Enter},
    {0x25, K::L},
    {0x26, K::J},
    {0x27, K::Quote},
    {0x28, K::K},
    {0x29, K::Semicolon},
    {0x2A, K::Backslash},
    {0x2B, K::Comma},
    {0x2C, K::Slash},
    {0x2D, K::N},
    {0x2E, K::M},
    {0x2F, K::Period},
    {0x30, K::Tab},
    {0x31, K::Space},
    {0x32, K::Backquote},
    {0x33, K::Backspace},
    {0x35, K::Escape},
    {0x36, K::MetaRight},
    {0x37, K::MetaLeft},
    {0x38, K::ShiftLeft},
    {0x39, K::CapsLock},
    {0x3A, K::AltLeft},
    {0x3B, K::ControlLeft},
    {0x3C, K::ShiftRight},
    {0x3D, K::AltRight},
    {0x3E, K::ControlRight},
    {0x40, K::F17},
    {0x41, K::NumpadDecimal},
    {0x43, K::NumpadMultiply},
    {0x45, K::NumpadAdd},
    {0x47, K::NumLock},
    {0x48, K::AudioVolumeUp},
    {0x49, K::AudioVolumeDown},
    {0x4A, K::AudioVolumeMute},
    {0x4B, K::NumpadDivide},
    {0x4C, K::NumpadEnter},
    {0x4E, K::NumpadSubtract},
    {0x4F, K::F18},
    {0x50, K::F19},
    {0x51, K::NumpadEqual},
    {0x52, K::Numpad0},
    {0x53, K::Numpad1},
    {0x54, K::Numpad2},
    {0x55, K::Numpad3},
    {0x56, K::Numpad4},
    {0x57, K::Numpad5},
    {0x58, K::Numpad6},
    {0x59, K::Numpad7},
    {0x5A, K::F20},
    {0x5B, K::Numpad8},
    {0x5C, K::Numpad9},
    {0x5D, K::IntlYen},
    {0x5E, K::IntlRo},
    {0x5F, K::NumpadComma},
    {0x60, K::F5},
    {0x61, K::F6},
    {0x62, K::F7},
    {0x63, K::F3},
    {0x64, K::F8},
    {0x65, K::F9},
    {0x66, K::Lang2},
    {0x67, K::F11},
    {0x68, K::Lang1},
    {0x69, K::F13},
    {0x6A, K::F16},
    {0x6B, K::F14},
    {0x6D, K::F10},
    {0x6E, K::ContextMenu},
    {0x6F, K::F12},
    {0x71, K::F15},
    {0x72, K::Insert},
    {0x73, K::Home},
    {0x74, K::PageUp},
    {0x75, K::Delete},
    {0x76, K::F4},
    {0x77, K::End},
    {0x78, K::F2},
    {0x79, K::PageDown},
    {0x7A, K::F1},
    {0x7B, K::ArrowLeft},
    {0x7C, K::ArrowRight},
    {0x7D, K::ArrowDown},
    {0x7E, K::ArrowUp},
};

template <size_t N>
constexpr std::array<PhKey, 512>
indexed(const std::pair<uint16_t, PhKey> (&table)[N]) {
  std::array<PhKey, 512> out{};
  for (const auto &[code, key] : table)
    out[code] = key;
  return out;
}

constexpr auto kEvdevIndex = indexed(kEvdev);
constexpr auto kWindowsIndex = indexed(kWindows);
constexpr auto kMacIndex = indexed(kMac);

constexpr std::array<const char *, kPhKeyCount> namesByKey() {
  std::array<const char *, kPhKeyCount> out{};
  for (const auto &[key, name] : kKeyNames)
    out[static_cast<size_t>(key)] = name;
  return out;
}

constexpr auto kNamesByKey = namesByKey();

PhKey lookup(const std::array<PhKey, 512> &index, uint32_t code) {
  return code < index.size() ? index[code] : PhKey::None;
}

} // namespace

std::string_view phKeyName(PhKey key) {
  const auto i = static_cast<size_t>(key);
  return i < kNamesByKey.size() && kNamesByKey[i] ? kNamesByKey[i] : "";
}

PhKey phKeyFromName(std::string_view name) {
  auto lower = [](char c) { return PhString::toAsciiLower(c); };
  for (const auto &[key, keyName] : kKeyNames) {
    const std::string_view candidate(keyName);
    if (candidate.size() == name.size() &&
        std::equal(candidate.begin(), candidate.end(), name.begin(),
                   [&](char a, char b) { return lower(a) == lower(b); }))
      return key;
  }
  return PhKey::None;
}

PhKey phKeyFromEvdev(uint32_t code) { return lookup(kEvdevIndex, code); }

PhKey phKeyFromWindowsScanCode(uint32_t code) {
  return lookup(kWindowsIndex, code);
}

PhKey phKeyFromRawInput(uint32_t makeCode, bool e0, bool e1,
                        uint32_t virtualKey) {
  // Pause is E1 1D and then a 45 that belongs to it (VKey FF); 45 on its own
  // is Num Lock, and Ctrl+Pause is E0 46.
  if (e1)
    return makeCode == 0x1D ? PhKey::Pause : PhKey::None;
  if (makeCode == 0x45 && !e0)
    return virtualKey == 0xFF ? PhKey::None : PhKey::NumLock;
  if (makeCode == 0x46 && e0)
    return PhKey::Pause;
  // Alt+Print Screen has a code of its own.
  if (makeCode == 0x54 && !e0)
    return PhKey::PrintScreen;
  return phKeyFromWindowsScanCode(makeCode | (e0 ? 0x100u : 0u));
}

PhKey phKeyFromMacKeyCode(uint32_t code) { return lookup(kMacIndex, code); }

PH_REGISTRATION {
  auto keys = PhEnum<PhKey>("Key");
  keys.module("Input").value("None", PhKey::None);
  for (const auto &[key, name] : kKeyNames)
    keys.value(name, key);

  PhEnum<PhInputScope>("InputScope")
      .module("Input")
      .value("View", PhInputScope::View)
      .value("Application", PhInputScope::Application)
      .value("System", PhInputScope::System);

  PhEnum<PhMouseButton>("MouseButton")
      .module("Input")
      .value("Left", PhMouseButton::Left)
      .value("Right", PhMouseButton::Right)
      .value("Middle", PhMouseButton::Middle)
      .value("Back", PhMouseButton::Back)
      .value("Forward", PhMouseButton::Forward);

  PhEnum<PhGamepadButton>("GamepadButton")
      .module("Input")
      .value("South", PhGamepadButton::South)
      .value("East", PhGamepadButton::East)
      .value("West", PhGamepadButton::West)
      .value("North", PhGamepadButton::North)
      .value("Back", PhGamepadButton::Back)
      .value("Guide", PhGamepadButton::Guide)
      .value("Start", PhGamepadButton::Start)
      .value("LeftStick", PhGamepadButton::LeftStick)
      .value("RightStick", PhGamepadButton::RightStick)
      .value("LeftShoulder", PhGamepadButton::LeftShoulder)
      .value("RightShoulder", PhGamepadButton::RightShoulder)
      .value("DpadUp", PhGamepadButton::DpadUp)
      .value("DpadDown", PhGamepadButton::DpadDown)
      .value("DpadLeft", PhGamepadButton::DpadLeft)
      .value("DpadRight", PhGamepadButton::DpadRight)
      .value("Misc1", PhGamepadButton::Misc1)
      .value("RightPaddle1", PhGamepadButton::RightPaddle1)
      .value("LeftPaddle1", PhGamepadButton::LeftPaddle1)
      .value("RightPaddle2", PhGamepadButton::RightPaddle2)
      .value("LeftPaddle2", PhGamepadButton::LeftPaddle2)
      .value("Touchpad", PhGamepadButton::Touchpad)
      .value("LeftTrigger", PhGamepadButton::LeftTrigger)
      .value("RightTrigger", PhGamepadButton::RightTrigger);

  PhEnum<PhGamepadAxis>("GamepadAxis")
      .module("Input")
      .value("LeftX", PhGamepadAxis::LeftX)
      .value("LeftY", PhGamepadAxis::LeftY)
      .value("RightX", PhGamepadAxis::RightX)
      .value("RightY", PhGamepadAxis::RightY)
      .value("LeftTrigger", PhGamepadAxis::LeftTrigger)
      .value("RightTrigger", PhGamepadAxis::RightTrigger);
}
