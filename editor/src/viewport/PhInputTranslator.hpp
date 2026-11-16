#pragma once

#include <event/PhEvent.hpp>
#include <input/PhInput.hpp>

#include <QInputDevice>
#include <QKeyEvent>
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
  if (mods & Qt::MetaModifier)
    result |= PhModMeta;
  return result;
}

inline PhMouseButton toPhMouseButton(Qt::MouseButton button) {
  switch (button) {
  case Qt::RightButton:
    return PhMouseButton::Right;
  case Qt::MiddleButton:
    return PhMouseButton::Middle;
  case Qt::BackButton:
    return PhMouseButton::Back;
  case Qt::ForwardButton:
    return PhMouseButton::Forward;
  default:
    return PhMouseButton::Left;
  }
}

// For an event with no native code to go by (synthesised, or a platform
// that does not pass one): what the key types, mapped back to where it
// usually is. Only the keys whose place does not depend on the layout.
inline PhKey phKeyFromQtKey(int key, Qt::KeyboardModifiers mods) {
  const bool keypad = mods & Qt::KeypadModifier;
  if (key >= Qt::Key_A && key <= Qt::Key_Z)
    return static_cast<PhKey>(static_cast<int>(PhKey::A) + key - Qt::Key_A);
  if (key >= Qt::Key_1 && key <= Qt::Key_9)
    return static_cast<PhKey>(
        static_cast<int>(keypad ? PhKey::Numpad1 : PhKey::Digit1) + key -
        Qt::Key_1);
  if (key == Qt::Key_0)
    return keypad ? PhKey::Numpad0 : PhKey::Digit0;
  if (key >= Qt::Key_F1 && key <= Qt::Key_F12)
    return static_cast<PhKey>(static_cast<int>(PhKey::F1) + key - Qt::Key_F1);
  if (key >= Qt::Key_F13 && key <= Qt::Key_F24)
    return static_cast<PhKey>(static_cast<int>(PhKey::F13) + key - Qt::Key_F13);
  switch (key) {
  case Qt::Key_Escape:
    return PhKey::Escape;
  case Qt::Key_Tab:
  case Qt::Key_Backtab:
    return PhKey::Tab;
  case Qt::Key_Backspace:
    return PhKey::Backspace;
  case Qt::Key_Return:
    return PhKey::Enter;
  case Qt::Key_Enter:
    return keypad ? PhKey::NumpadEnter : PhKey::Enter;
  case Qt::Key_Insert:
    return PhKey::Insert;
  case Qt::Key_Delete:
    return PhKey::Delete;
  case Qt::Key_Pause:
    return PhKey::Pause;
  case Qt::Key_Print:
    return PhKey::PrintScreen;
  case Qt::Key_Home:
    return PhKey::Home;
  case Qt::Key_End:
    return PhKey::End;
  case Qt::Key_Left:
    return PhKey::ArrowLeft;
  case Qt::Key_Up:
    return PhKey::ArrowUp;
  case Qt::Key_Right:
    return PhKey::ArrowRight;
  case Qt::Key_Down:
    return PhKey::ArrowDown;
  case Qt::Key_PageUp:
    return PhKey::PageUp;
  case Qt::Key_PageDown:
    return PhKey::PageDown;
  case Qt::Key_Shift:
    return PhKey::ShiftLeft;
  case Qt::Key_Control:
    return PhKey::ControlLeft;
  case Qt::Key_Meta:
    return PhKey::MetaLeft;
  case Qt::Key_Alt:
    return PhKey::AltLeft;
  case Qt::Key_CapsLock:
    return PhKey::CapsLock;
  case Qt::Key_NumLock:
    return PhKey::NumLock;
  case Qt::Key_ScrollLock:
    return PhKey::ScrollLock;
  case Qt::Key_Menu:
    return PhKey::ContextMenu;
  case Qt::Key_Space:
    return PhKey::Space;
  default:
    return PhKey::None;
  }
}

// The physical key. Native codes first: they say where the key is whatever
// the layout, which is what PhKey means.
inline PhKey toPhKey(const QKeyEvent *e) {
  PhKey key = PhKey::None;
#if defined(Q_OS_WIN)
  key = phKeyFromWindowsScanCode(e->nativeScanCode());
#elif defined(Q_OS_MACOS)
  key = phKeyFromMacKeyCode(e->nativeVirtualKey());
#else
  // X11 and Wayland both report the X keycode: evdev's plus 8.
  if (e->nativeScanCode() > 8)
    key = phKeyFromEvdev(e->nativeScanCode() - 8);
#endif
  return key != PhKey::None ? key : phKeyFromQtKey(e->key(), e->modifiers());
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
