#include "window/PhEditorOnTop.hpp"

#include <output/PhCompositeWindow.hpp>

#include <QEvent>
#include <QGuiApplication>
#include <QWindow>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

// The editor's own windows. Not its popups and tooltips, which Qt keeps above
// everything anyway and which close on their own; not a window with no native
// window behind it, such as a QQuickWidget's offscreen one.
bool isEditorWindow(const QWindow *window) {
  if (!window->isTopLevel() || !window->handle())
    return false;
  switch (window->type()) {
  case Qt::Popup:
  case Qt::ToolTip:
  case Qt::Desktop:
  case Qt::ForeignWindow:
    return false;
  default:
    return true;
  }
}

} // namespace

PhEditorOnTop::PhEditorOnTop(QObject *parent) : QObject(parent) {
  qApp->installEventFilter(this);
}

void PhEditorOnTop::setEnabled(bool enabled) {
  if (_enabled == enabled)
    return;
  _enabled = enabled;
  apply();
  emit enabledChanged(enabled);
}

void PhEditorOnTop::setEditorShown(bool shown) {
  if (_editorShown == shown)
    return;
  _editorShown = shown;
  apply();
}

void PhEditorOnTop::apply() {
  applyToWindows();
  PhCompositeWindow::setKeepAbove(!(_enabled && _editorShown));
}

void PhEditorOnTop::applyToWindows() {
  for (QWindow *window : QGuiApplication::allWindows())
    if (isEditorWindow(window))
      applyTo(window);
}

void PhEditorOnTop::applyTo(QWindow *window) const {
#ifdef Q_OS_WIN
  // Directly rather than through Qt's window flags: a QWidget keeps a copy of
  // its own, and changing them has its window hidden and shown again.
  SetWindowPos(reinterpret_cast<HWND>(window->winId()),
               _enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
  window->setFlag(Qt::WindowStaysOnTopHint, _enabled);
#endif
}

bool PhEditorOnTop::eventFilter(QObject *watched, QEvent *event) {
  // A window shown while the mode is on: a dialog, a panel floated off, the
  // editor back from the tray. Every time it is shown, not only the first:
  // a window whose flags Qt changes is put back among the ordinary ones.
  if (_enabled && event->type() == QEvent::Show && watched->isWindowType()) {
    auto *window = static_cast<QWindow *>(watched);
    if (isEditorWindow(window))
      applyTo(window);
  }
  return QObject::eventFilter(watched, event);
}
