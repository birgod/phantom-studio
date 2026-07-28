#include "PhAboutDialog.hpp"
#include "PhEditor.hpp"
#include "PhIconProvider.hpp"

#include <PhEngine.hpp>
#include <PhPluginServer.hpp>
#include <PhVersion.hpp>
#include <QDialog>
#include <QFile>
#include <QPalette>
#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

QString PhAboutModel::name() const {
  return QString::fromStdString(PhVersion::name());
}

QString PhAboutModel::version() const {
  return QString::fromStdString(PhVersion::version());
}

QString PhAboutModel::commit() const {
  return QString::fromStdString(PhVersion::commit());
}

QString PhAboutModel::buildStamp() const {
  return QString::fromStdString(PhVersion::full());
}

namespace {

// Flattened once, in load order, so the QML index and licenseText() agree.
struct LicenseEntry {
  QString plugin;
  QString name;
  QString spdx;
  QString file; // absolute, empty when the entry names none
};

QList<LicenseEntry> collectLicenses() {
  QList<LicenseEntry> entries;
  auto *plugins = PhEngine::getInstance().getSubsystem<PhPluginServer>();
  if (!plugins)
    return entries;

  for (const PhPluginInfo &plugin : plugins->plugins()) {
    for (const PhPluginLicense &license : plugin.licenses) {
      LicenseEntry entry;
      entry.plugin = QString::fromStdString(plugin.name);
      entry.name = QString::fromStdString(license.name);
      entry.spdx = QString::fromStdString(license.spdx);
      if (!license.file.empty())
        entry.file = QString::fromStdString(plugin.bundleDir) + "/" +
                     QString::fromStdString(license.file);
      entries.append(entry);
    }
  }
  return entries;
}

} // namespace

QVariantList PhAboutModel::licenses() const {
  QVariantList out;
  for (const LicenseEntry &entry : collectLicenses()) {
    QVariantMap row;
    row["plugin"] = entry.plugin;
    row["name"] = entry.name;
    row["spdx"] = entry.spdx;
    row["hasText"] = !entry.file.isEmpty() && QFile::exists(entry.file);
    out.append(row);
  }
  return out;
}

QString PhAboutModel::licenseText(int index) const {
  const QList<LicenseEntry> entries = collectLicenses();
  if (index < 0 || index >= entries.size())
    return {};

  QFile file(entries[index].file);
  if (entries[index].file.isEmpty() || !file.open(QIODevice::ReadOnly))
    return {};
  return QString::fromUtf8(file.readAll());
}

void PhAboutModel::close() { emit closeRequested(); }

void phShowAboutDialog(QWidget *parent) {
  QDialog dialog(parent);
  dialog.setWindowTitle(
      QObject::tr("About %1").arg(QString::fromStdString(PhVersion::name())));
  dialog.setModal(true);

  auto *view = new QQuickWidget(&dialog);
  // The view follows the window, not the other way round. Sizing the window to
  // the item cannot work here: the licence page appears while the dialog is
  // already on screen, and a QDialog does not re-lay-out for an item that grew.
  view->setResizeMode(QQuickWidget::SizeRootObjectToView);
  view->setClearColor(dialog.palette().color(QPalette::Window));
  // Room for the licence list; the card centres in it.
  dialog.resize(520, 420);

  // Parented to the view: the model has to outlive the QML that reads it (see
  // PhSettingsDialog for what happens when it does not).
  auto *model = new PhAboutModel(view);
  QObject::connect(model, &PhAboutModel::closeRequested, &dialog,
                   &QDialog::accept);

  PhIconProvider::install(view->engine());

  auto *ctx = view->rootContext();
  ctx->setContextProperty("editor", &PhEditor::getInstance());
  ctx->setContextProperty("theme", PhEditor::getInstance().theme());
  ctx->setContextProperty("about", model);
  view->setSource(QUrl("qrc:/src/window/AboutDialog.qml"));

  auto *layout = new QVBoxLayout(&dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(view);

  dialog.exec();
}
