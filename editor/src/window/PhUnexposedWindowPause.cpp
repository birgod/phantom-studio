#include "PhUnexposedWindowPause.hpp"
#include <PhLog.hpp>
#include <QApplication>
#include <QEvent>
#include <QWindow>
#include <algorithm>

PhUnexposedWindowPause::PhUnexposedWindowPause() {
  qApp->installEventFilter(this);
}

PhUnexposedWindowPause::~PhUnexposedWindowPause() {
  qApp->removeEventFilter(this);
  for (const auto &widget : _paused)
    if (widget)
      widget->setUpdatesEnabled(true);
}

bool PhUnexposedWindowPause::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() != QEvent::Expose)
    return false;
  auto *window = qobject_cast<QWindow *>(watched);
  if (!window || !window->isTopLevel())
    return false;
  const auto widgets = QApplication::topLevelWidgets();
  const auto found =
      std::find_if(widgets.begin(), widgets.end(), [window](QWidget *widget) {
        return widget->windowHandle() == window;
      });
  if (found == widgets.end())
    return false;
  QWidget *widget = *found;

  std::erase_if(_paused, [](const QPointer<QWidget> &w) { return !w; });
  const auto paused = std::find(_paused.begin(), _paused.end(), widget);
  if (!window->isExposed()) {
    // A window someone else stopped updating is theirs to start again.
    if (paused == _paused.end() && widget->updatesEnabled()) {
      widget->setUpdatesEnabled(false);
      _paused.emplace_back(widget);
      PH_LOG_DEBUG("Window '{}' is not seen: it stops composing",
                   widget->windowTitle().toStdString());
    }
  } else if (paused != _paused.end()) {
    // Before Qt handles the expose, so what it draws now is the whole window.
    _paused.erase(paused);
    widget->setUpdatesEnabled(true);
    PH_LOG_DEBUG("Window '{}' is seen again: it composes",
                 widget->windowTitle().toStdString());
  }
  return false;
}
