#include "PhSettingsDialog.hpp"
#include "PhEditor.hpp"
#include "PhSettingsModel.hpp"

#include <QDialog>
#include <QPalette>
#include <QPointer>
#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {
QPointer<QDialog> g_settingsDialog;
}

void phShowSettingsDialog(QWidget *parent) {
  if (g_settingsDialog) {
    g_settingsDialog->show();
    g_settingsDialog->raise();
    g_settingsDialog->activateWindow();
    return;
  }

  auto *dialog = new QDialog(parent);
  dialog->setWindowTitle(QObject::tr("Settings"));
  dialog->setModal(false);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->resize(720, 480);

  auto *model = new PhSettingsModel(dialog);

  auto *view = new QQuickWidget(dialog);
  view->setResizeMode(QQuickWidget::SizeRootObjectToView);
  view->setClearColor(dialog->palette().color(QPalette::Window));

  auto *ctx = view->rootContext();
  ctx->setContextProperty("editor", &PhEditor::getInstance());
  ctx->setContextProperty("theme", PhEditor::getInstance().theme());
  ctx->setContextProperty("settingsModel", model);
  view->setSource(QUrl("qrc:/src/settings/SettingsWindow.qml"));

  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(view);

  g_settingsDialog = dialog;
  dialog->show();
}
