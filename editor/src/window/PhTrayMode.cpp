#include "window/PhTrayMode.hpp"

#include "common/PhBranding.hpp"
#include "settings/PhOutputBindingModel.hpp"

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>

PhTrayMode::PhTrayMode(QWidget *mainWindow,
                       std::function<void()> showMainWindow)
    : QObject(mainWindow), _mainWindow(mainWindow),
      _showMainWindow(std::move(showMainWindow)) {
  if (!QSystemTrayIcon::isSystemTrayAvailable())
    return;

  // The master switch the Output settings page offers, the same object type,
  // so the tray and the page cannot disagree about it.
  _outputSwitch = new PhOutputBindingModel(this);

  _menu = new QMenu();
  _toggle = _menu->addAction(QString());
  connect(_toggle, &QAction::triggered, this,
          [this] { _active ? leave() : enter(); });
  _menu->addSeparator();
  _outputs = _menu->addAction(tr("Send to Outputs"));
  _outputs->setCheckable(true);
  connect(_outputs, &QAction::triggered, this,
          [this](bool on) { _outputSwitch->setOutputEnabled(on); });
  connect(_outputSwitch, &PhOutputBindingModel::changed, this,
          &PhTrayMode::updateMenu);
  _menu->addSeparator();
  connect(_menu->addAction(tr("Quit")), &QAction::triggered, this,
          &PhTrayMode::quit);
  // Read the switch as it is now, not as it was when the menu was built: the
  // settings page may have changed it since.
  connect(_menu, &QMenu::aboutToShow, this, &PhTrayMode::updateMenu);

  _icon = new QSystemTrayIcon(PhBranding::appIcon(), this);
  _icon->setContextMenu(_menu);
  connect(_icon, &QSystemTrayIcon::activated, this,
          [this](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger ||
                reason == QSystemTrayIcon::DoubleClick) {
              if (_active)
                leave();
            }
          });
  updateMenu();
  _icon->show();
}

PhTrayMode::~PhTrayMode() {
  // The menu has no parent: a QSystemTrayIcon does not take its context menu.
  delete _menu;
}

bool PhTrayMode::isAvailable() const { return _icon != nullptr; }

void PhTrayMode::enter(bool announce) {
  if (_active || !isAvailable())
    return;
  emit aboutToEnter();
  _hidden.clear();
  // Every editor window showing, whatever it is -- the main window, a panel
  // floated off it, a dialog left open. Popups and tooltips close on their own.
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    if (!widget->isVisible() || widget->windowType() == Qt::Popup ||
        widget->windowType() == Qt::ToolTip)
      continue;
    _hidden.append(widget);
  }
  for (const auto &widget : _hidden)
    if (widget)
      widget->hide();
  _active = true;
  updateMenu();
  // Not counted as told when quiet: hidden by hand later, it is news then.
  if (announce && !_toldOnce) {
    _toldOnce = true;
    _icon->showMessage(tr("Phantom Studio is still running"),
                       tr("The outputs go on. Click the icon to bring the "
                          "editor back."),
                       QSystemTrayIcon::Information, 4000);
  }
  emit activeChanged(true);
}

void PhTrayMode::leave() {
  if (!_active)
    return;
  for (const auto &widget : _hidden)
    if (widget && widget != _mainWindow)
      widget->show();
  _hidden.clear();
  if (_mainWindow) {
    if (_showMainWindow)
      _showMainWindow();
    else
      _mainWindow->show();
    _mainWindow->raise();
    _mainWindow->activateWindow();
  }
  _active = false;
  updateMenu();
  emit activeChanged(false);
}

void PhTrayMode::quit() {
  // Where it is, shown or not. Bringing the editor back first put a window on
  // screen only to close it before it had drawn anything: a white flash on the
  // way out.
  //
  // After the menu's own handler has returned: closing the main window tears
  // down the tray icon, and with it the menu this was triggered from.
  QTimer::singleShot(0, _mainWindow, [window = QPointer(_mainWindow)] {
    if (window)
      window->close();
  });
}

void PhTrayMode::updateMenu() {
  if (!_icon)
    return;
  _toggle->setText(_active ? tr("Show Editor") : tr("Hide to Tray"));
  _outputs->setChecked(_outputSwitch->outputEnabled());
  _icon->setToolTip(_active ? tr("Phantom Studio — running in the tray")
                            : tr("Phantom Studio"));
}
