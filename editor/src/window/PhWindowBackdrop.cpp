#include "window/PhWindowBackdrop.hpp"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QPalette>
#include <QWidget>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

#ifdef Q_OS_WIN
// Qt answers WM_ERASEBKGND as done without painting anything -- its backing
// store will cover the window soon enough -- which leaves the window white
// until it does. Answered here first, with the fill Qt skips.
class PhBackdropFilter : public QAbstractNativeEventFilter {
public:
  bool nativeEventFilter(const QByteArray &, void *message,
                         qintptr *result) override {
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg->message != WM_ERASEBKGND)
      return false;
    // Only a window of ours, and not one that is meant to be seen through.
    const QWidget *widget = QWidget::find(reinterpret_cast<WId>(msg->hwnd));
    if (!widget || !widget->isWindow() ||
        widget->testAttribute(Qt::WA_TranslucentBackground))
      return false;

    // The theme's background: PhTheme::applyToApplication.
    const QColor color = QApplication::palette().color(QPalette::Window);
    RECT client;
    GetClientRect(msg->hwnd, &client);
    const HBRUSH brush =
        CreateSolidBrush(RGB(color.red(), color.green(), color.blue()));
    FillRect(reinterpret_cast<HDC>(msg->wParam), &client, brush);
    DeleteObject(brush);
    if (result)
      *result = 1;
    return true;
  }
};
#endif

} // namespace

void phInstallWindowBackdrop() {
#ifdef Q_OS_WIN
  static PhBackdropFilter filter;
  qApp->installNativeEventFilter(&filter);
#endif
}
