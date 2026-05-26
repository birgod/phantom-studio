#pragma once

#include <PhEvent.hpp>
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

inline PhMouseButtonEvent toPhMouseButtonEvent(QMouseEvent *e,
                                               PhMouseButtonEvent::Action action) {
  return PhMouseButtonEvent{
      .button = toPhButton(e->button()),
      .action = action,
      .x = static_cast<float>(e->position().x()),
      .y = static_cast<float>(e->position().y()),
      .modifiers = toPhModifiers(e->modifiers()),
  };
}

inline PhMouseMoveEvent toPhMouseMoveEvent(QMouseEvent *e,
                                           float prevX = 0.0f,
                                           float prevY = 0.0f) {
  return PhMouseMoveEvent{
      .x = static_cast<float>(e->position().x()),
      .y = static_cast<float>(e->position().y()),
      .dx = static_cast<float>(e->position().x()) - prevX,
      .dy = static_cast<float>(e->position().y()) - prevY,
  };
}

inline PhMouseScrollEvent toPhMouseScrollEvent(QWheelEvent *e) {
  return PhMouseScrollEvent{
      .dx = static_cast<float>(e->angleDelta().x()),
      .dy = static_cast<float>(e->angleDelta().y()),
  };
}

} // namespace PhInputTranslator
