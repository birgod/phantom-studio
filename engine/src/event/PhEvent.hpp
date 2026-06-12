#pragma once

#include <cstdint>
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
  float dx;
  float dy;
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

using PhEvent =
    std::variant<PhMouseButtonEvent, PhMouseMoveEvent, PhMouseScrollEvent,
                 PhViewportResizeEvent, PhKeyEvent, PhQuitEvent>;
