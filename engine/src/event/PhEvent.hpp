#pragma once

#include <cstdint>
#include <string>
#include <variant>

enum PhModifiers : uint32_t {
  PhModNone = 0,
  PhModShift = 1 << 0,
  PhModCtrl = 1 << 1,
  PhModAlt = 1 << 2,
  PhModMeta = 1 << 3,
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

// What an editor view hands its scene: the pointer over it and its size --
// what the editing tools (gizmos, the camera controller) need. Keys and
// gamepads are input state, kept by PhInputServer.
using PhEvent = std::variant<PhMouseButtonEvent, PhMouseMoveEvent,
                             PhMouseScrollEvent, PhViewportResizeEvent>;

enum class PhEventSource {
  Unknown,
  Engine,
  Qt,
  Network,
  Script,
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
