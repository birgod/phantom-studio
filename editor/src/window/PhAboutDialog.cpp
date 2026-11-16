#include "window/PhAboutDialog.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include <PhEngine.hpp>
#include <core/PhVersion.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>

#include <QDialog>
#include <QFile>
#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <toml++/toml.hpp>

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

QString PhAboutModel::copyright() const {
  return QString::fromStdString(PhVersion::copyright());
}

namespace {

// Flattened once, in a stable order, so the QML index and licenseText() agree.
struct LicenseEntry {
  QString component; // who ships it: "Phantom Studio" or a plugin's name
  QString name;
  QString spdx;
  QString file; // absolute, empty when the entry names none
};

// What the engine and editor link against. Gathered at build time into
// licenses/index.toml (tools/licenses/collect.py) from the conan packages this
// build resolved and the vendored submodules, so it cannot drift from what was
// actually linked.
QList<LicenseEntry> collectEngineLicenses() {
  QList<LicenseEntry> entries;
  const QString root =
      QString::fromStdString(PhFilePath::toUtf8(PhFilePath::resolve("exe://")));

  PhFile file(
      PhFilePath::toUtf8(PhFilePath::resolve("exe://licenses/index.toml")));
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return entries;

  try {
    const auto table = toml::parse(file.readAll());
    const auto *licenses = table["license"].as_array();
    if (!licenses)
      return entries;
    for (const auto &node : *licenses) {
      const auto *item = node.as_table();
      if (!item)
        continue;
      LicenseEntry entry;
      entry.component = QString::fromStdString(
          (*item)["component"].value_or(std::string{"Engine"}));
      entry.name =
          QString::fromStdString((*item)["name"].value_or(std::string{}));
      entry.spdx =
          QString::fromStdString((*item)["spdx"].value_or(std::string{}));
      const auto path = (*item)["file"].value_or(std::string{});
      if (!path.empty())
        entry.file = root + "/" + QString::fromStdString(path);
      entries.append(entry);
    }
  } catch (const std::exception &) {
    // A damaged index costs the list, not the dialog.
  }
  return entries;
}

QList<LicenseEntry> collectPluginLicenses() {
  QList<LicenseEntry> entries;
  auto *plugins = PhEngine::getInstance().getSubsystem<PhPluginServer>();
  if (!plugins)
    return entries;

  for (const PhPluginInfo &plugin : plugins->plugins()) {
    for (const PhPluginLicense &license : plugin.licenses) {
      LicenseEntry entry;
      entry.component = QString::fromStdString(plugin.name);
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

QList<LicenseEntry> collectLicenses() {
  return collectEngineLicenses() + collectPluginLicenses();
}

} // namespace

QVariantList PhAboutModel::licenses() const {
  QVariantList out;
  for (const LicenseEntry &entry : collectLicenses()) {
    QVariantMap row;
    row["component"] = entry.component;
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
  // The page paints its own background; see PhMainWindow::createQuickWidget.
  view->setClearColor(Qt::transparent);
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
