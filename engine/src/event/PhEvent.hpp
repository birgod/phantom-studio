#pragma once

#include <cstdint>
#include <string>
#include <variant>

enum PhModifiers : uint32_t {
  PhModNone = 0,
  PhModShift = 1 << 0,
  PhModCtrl = 1 << 1,
  PhModAlt = 1 << 2,
};

struct PhMouseButtonEvent {
  enum class Button { Left, Right, Middle, Other };
  enum class Action { Press, Release };
  Button button;
  Action action;
  float x;
  float y;
  uint32_t modifiers;
};

struct PhMouseMoveEvent {
  float x;
  float y;
  float dx;
  float dy;
  uint32_t modifiers = PhModNone;
};

struct PhMouseScrollEvent {
  // Wheel = discrete mouse wheel notches; Touchpad = precise 2-finger scroll.
  enum class Source { Wheel, Touchpad };
  // Scroll = translation gesture; Zoom = pinch.
  enum class Gesture { Scroll, Zoom };
  float dx = 0.0f;
  float dy = 0.0f;
  uint32_t modifiers = PhModNone;
  Source source = Source::Wheel;
  Gesture gesture = Gesture::Scroll;
};

struct PhViewportResizeEvent {
  uint32_t width;
  uint32_t height;
};

struct PhKeyEvent {
  enum class Action { Press, Release, Repeat };
  uint32_t keycode;
  uint32_t scancode;
  Action action;
  uint32_t modifiers;
};

struct PhQuitEvent {};

enum class PhInputDeviceType {
  Joystick,
  Gamepad,
};

struct PhInputAxisEvent {
  PhInputDeviceType deviceType;
  uint32_t deviceId;
  uint8_t axis;
  float value;
};

struct PhInputButtonEvent {
  PhInputDeviceType deviceType;
  uint32_t deviceId;
  uint8_t button;
  bool pressed;
};

struct PhInputHatEvent {
  uint32_t deviceId;
  uint8_t hat;
  uint8_t value;
};

struct PhInputDeviceEvent {
  enum class Action { Added, Removed, Remapped };

  PhInputDeviceType deviceType;
  uint32_t deviceId;
  Action action;
};

struct PhInputSensorEvent {
  uint32_t deviceId;
  int32_t sensorType;
  float x;
  float y;
  float z;
  uint64_t sensorTimestamp;
};

using PhEvent =
    std::variant<PhMouseButtonEvent, PhMouseMoveEvent, PhMouseScrollEvent,
                 PhViewportResizeEvent, PhKeyEvent, PhQuitEvent,
                 PhInputAxisEvent, PhInputButtonEvent, PhInputHatEvent,
                 PhInputDeviceEvent, PhInputSensorEvent>;

enum class PhEventSource {
  Unknown,
  Engine,
  SDL,
  Qt,
  Network,
  Script,
};

enum class PhEventPollMode {
  All,
  InputDevicesOnly,
};

enum class PhEventTargetKind {
  Global,
  Scene,
  Viewport,
  Resource,
};

struct PhEventTarget {
  PhEventTargetKind kind = PhEventTargetKind::Global;
  std::string ownerId;
  uint64_t viewportId = 0;
};

struct PhEventEnvelope {
  PhEventSource source = PhEventSource::Unknown;
  PhEventTarget target;
  uint64_t sequence = 0;
  uint64_t timestampNs = 0;
  PhEvent event;
};
