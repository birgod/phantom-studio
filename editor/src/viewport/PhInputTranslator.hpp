#pragma once

#include <PhEvent.hpp>
#include <QInputDevice>
#include <QMouseEvent>
#include <QWheelEvent>

namespace PhInputTranslator {

inline PhMouseButtonEvent::Button toPhButton(Qt::MouseButton button) {
  switch (button) {
  case Qt::LeftButton:
    return PhMouseButtonEvent::Button::Left;
  case Qt::RightButton:
    return PhMouseButtonEvent::Button::Right;
  case Qt::MiddleButton:
    return PhMouseButtonEvent::Button::Middle;
  default:
    return PhMouseButtonEvent::Button::Other;
  }
}

inline uint32_t toPhModifiers(Qt::KeyboardModifiers mods) {
  uint32_t result = PhModNone;
  if (mods & Qt::ShiftModifier)
    result |= PhModShift;
  if (mods & Qt::ControlModifier)
    result |= PhModCtrl;
  if (mods & Qt::AltModifier)
    result |= PhModAlt;
  return result;
}

inline PhMouseButtonEvent
toPhMouseButtonEvent(QMouseEvent *e, PhMouseButtonEvent::Action action) {
  return PhMouseButtonEvent{
      .button = toPhButton(e->button()),
      .action = action,
      .x = static_cast<float>(e->position().x()),
      .y = static_cast<float>(e->position().y()),
      .modifiers = toPhModifiers(e->modifiers()),
  };
}

inline PhMouseMoveEvent toPhMouseMoveEvent(QMouseEvent *e, float prevX = 0.0f,
                                           float prevY = 0.0f) {
  return PhMouseMoveEvent{
      .x = static_cast<float>(e->position().x()),
      .y = static_cast<float>(e->position().y()),
      .dx = static_cast<float>(e->position().x()) - prevX,
      .dy = static_cast<float>(e->position().y()) - prevY,
      .modifiers = toPhModifiers(e->modifiers()),
  };
}

inline PhMouseScrollEvent toPhMouseScrollEvent(QWheelEvent *e) {
  // Wayland routes the mouse wheel and the touchpad through one wl_pointer, so
  // the device type is unreliable (a laptop pointer often reports TouchPad for
  // both). Scroll phases are the best discriminator; pixelDelta covers
  // platforms that omit the phase for precise touchpad scrolling.
  const bool touchpad =
      e->phase() != Qt::NoScrollPhase || !e->pixelDelta().isNull();

  PhMouseScrollEvent out;
  out.modifiers = toPhModifiers(e->modifiers());
  if (touchpad) {
    out.source = PhMouseScrollEvent::Source::Touchpad;
    // Precise 2-finger scroll reports pixelDelta; fall back to a scaled
    // angleDelta on the rare touchpad that only sends the latter.
    const QPoint px = e->pixelDelta();
    if (!px.isNull()) {
      out.dx = static_cast<float>(px.x());
      out.dy = static_cast<float>(px.y());
    } else {
      out.dx = static_cast<float>(e->angleDelta().x()) / 8.0f;
      out.dy = static_cast<float>(e->angleDelta().y()) / 8.0f;
    }
  } else {
    out.dx = static_cast<float>(e->angleDelta().x());
    out.dy = static_cast<float>(e->angleDelta().y());
  }
  return out;
}

} // namespace PhInputTranslator
