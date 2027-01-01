#include "settings/PhSettingsDialog.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "settings/PhAudioMixModel.hpp"
#include "settings/PhOutputBindingModel.hpp"
#include "settings/PhPluginModel.hpp"
#include "settings/PhSettingsModel.hpp"

#include <QDialog>
#include <QPointer>
#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {
QPointer<QDialog> g_settingsDialog;
QPointer<PhSettingsModel> g_settingsModel;

void showSection(const QString &section) {
  if (g_settingsModel && !section.isEmpty())
    g_settingsModel->showSection(section);
}
} // namespace

void phShowSettingsDialog(QWidget *parent, const QString &section) {
  if (g_settingsDialog) {
    showSection(section);
    g_settingsDialog->show();
    g_settingsDialog->raise();
    g_settingsDialog->activateWindow();
    return;
  }

  auto *dialog = new QDialog(parent);
  dialog->setWindowTitle(QObject::tr("Settings"));
  dialog->setModal(false);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->resize(960, 640);

  auto *view = new QQuickWidget(dialog);
  view->setResizeMode(QQuickWidget::SizeRootObjectToView);
  // The page paints its own background; see PhMainWindow::createQuickWidget.
  view->setClearColor(Qt::transparent);

  // Parented to the view, not to the dialog: the model has to outlive the QML
  // that reads it. ~QQuickWidget tears the item tree down in its own body,
  // which runs before ~QObject deletes its children, so the bindings are gone
  // by the time the model is. Parented to the dialog instead, the model (added
  // first) would be deleted first and every `settingsModel.x` binding would
  // re-evaluate against null on the way out.
  auto *model = new PhSettingsModel(view);
  g_settingsModel = model;
  // Parented alongside the settings model, for the same reason: a section page
  // (PhMeta::SettingsPage) binds to it and must not outlive its bindings.
  auto *plugins = new PhPluginModel(view);
  // A plugin brings its settings with it, and takes them along.
  QObject::connect(plugins, &PhPluginModel::pluginsChanged, model,
                   &PhSettingsModel::refresh);
  auto *outputBindings = new PhOutputBindingModel(view);
  auto *audioMix = new PhAudioMixModel(view);

  // Its own QQmlEngine, so it needs its own image provider: a property row can
  // hold a PhComboField, and those draw phicon glyphs.
  PhIconProvider::install(view->engine());

  auto *ctx = view->rootContext();
  ctx->setContextProperty("editor", &PhEditor::instance());
  ctx->setContextProperty("theme", PhEditor::instance().theme());
  ctx->setContextProperty("settingsModel", model);
  ctx->setContextProperty("pluginModel", plugins);
  ctx->setContextProperty("outputBindingModel", outputBindings);
  ctx->setContextProperty("audioMixModel", audioMix);
  view->setSource(QUrl("qrc:/src/settings/SettingsWindow.qml"));
  showSection(section); // once the page is there to scroll to it

  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(view);

  g_settingsDialog = dialog;
  dialog->show();
}
