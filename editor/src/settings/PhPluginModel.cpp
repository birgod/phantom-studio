#include "settings/PhPluginModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <core/PhActivity.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <plugin/PhPluginSettings.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QCoreApplication>
#include <QPointer>
#include <QUrl>
#include <algorithm>
#include <atomic>

namespace {

PhPluginServer *pluginServer() {
  return PhEditor::engine().findSubsystem<PhPluginServer>();
}

// What a section says now is saved, and told to the plugin server.
template <typename Section> void apply() {
  auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>();
  if (!settings)
    return;
  PhTypeInfo *type = PhTypeRegistry::getType<Section>();
  settings->saveScope(PhSettingsServer::scopeOf(type));
  settings->notifyChanged(type, {});
}

QString stateName(PhPluginState state) {
  switch (state) {
  case PhPluginState::Discovered:
    return QStringLiteral("Discovered");
  case PhPluginState::Disabled:
    return QStringLiteral("Disabled");
  case PhPluginState::Unsupported:
    return QStringLiteral("Unsupported");
  case PhPluginState::Incompatible:
    return QStringLiteral("Incompatible");
  case PhPluginState::Unresolved:
    return QStringLiteral("Unresolved");
  case PhPluginState::Failed:
    return QStringLiteral("Failed");
  case PhPluginState::Loaded:
    return QStringLiteral("Loaded");
  case PhPluginState::Active:
    return QStringLiteral("Active");
  }
  return {};
}

// Runs on the GUI thread, and only while `self` is alive.
template <typename F> void post(QPointer<PhPluginModel> self, F f) {
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [self = std::move(self), f = std::move(f)]() mutable {
        if (self)
          f(*self);
      },
      Qt::QueuedConnection);
}

void toggle(std::vector<std::string> &list, const std::string &id,
            bool present) {
  auto it = std::ranges::find(list, id);
  if (present && it == list.end())
    list.push_back(id);
  else if (!present && it != list.end())
    list.erase(it);
}

} // namespace

PhPluginModel::PhPluginModel(QObject *parent) : QObject(parent) {
  if (auto *server = pluginServer())
    _pluginsCallback = server->changed().connect(
        [this](const PhPluginsChangedEvent &) { emit pluginsChanged(); });
}

PhPluginModel::~PhPluginModel() {
  if (auto *server = pluginServer())
    server->changed().disconnect(_pluginsCallback);
}

bool PhPluginModel::reopenRequired() const {
  auto *server = pluginServer();
  return server &&
         std::ranges::any_of(server->plugins(), &PhPluginInfo::reopenRequired);
}

bool PhPluginModel::restartRequired() const {
  auto *server = pluginServer();
  return server &&
         std::ranges::any_of(server->plugins(), &PhPluginInfo::restartRequired);
}

bool PhPluginModel::projectOpen() const {
  return PhEditor::engine().project() != nullptr;
}

QVariantList PhPluginModel::plugins() const {
  QVariantList out;
  auto *server = pluginServer();
  if (!server)
    return out;

  const auto *project = PhEditor::engine().project()
                            ? PhSettingsServer::section<PhPluginSettings>()
                            : nullptr;
  for (const PhPluginInfo &info : server->plugins()) {
    QVariantMap plugin;
    const std::string range = project ? project->versionOf(info.id) : "";
    plugin["projectVersion"] = QString::fromStdString(range);
    plugin["versionFits"] = PhPluginManifest::satisfies(info.version, range);
    plugin["id"] = QString::fromStdString(info.id);
    plugin["name"] = QString::fromStdString(info.name);
    plugin["version"] = QString::fromStdString(info.version);
    plugin["author"] = QString::fromStdString(info.author);
    plugin["description"] = QString::fromStdString(info.description);
    plugin["category"] = QString::fromStdString(info.category);
    plugin["state"] = stateName(info.state);
    plugin["statusMessage"] = QString::fromStdString(info.statusMessage);
    plugin["active"] = info.isActive();
    plugin["enabled"] = info.enabled;
    QStringList neededBy;
    for (const auto &dependent : info.neededBy)
      neededBy.append(QString::fromStdString(dependent));
    plugin["neededBy"] = neededBy;
    plugin["resident"] = info.resident;
    plugin["reopenRequired"] = info.reopenRequired;
    plugin["restartRequired"] = info.restartRequired;
    plugin["bundleDir"] = QString::fromStdString(info.bundleDir);
    plugin["icon"] = info.icon.empty()
                         ? QString()
                         : QString::fromStdString("file://" + info.icon);
    plugin["keptOffHere"] = isKeptOffHere(plugin["id"].toString());
    plugin["quarantined"] = isQuarantined(plugin["id"].toString());

    QStringList depends;
    for (const auto &dependency : info.depends)
      depends.append(QString::fromStdString(dependency));
    plugin["depends"] = depends;

    QStringList provided;
    for (const auto &type : info.providedTypes)
      provided.append(QString::fromStdString(type));
    plugin["providedTypes"] = provided;

    QVariantList licenses;
    for (const auto &license : info.licenses) {
      QVariantMap entry;
      entry["name"] = QString::fromStdString(license.name);
      entry["spdx"] = QString::fromStdString(license.spdx);
      entry["file"] = QString::fromStdString(license.file);
      licenses.append(entry);
    }
    plugin["licenses"] = licenses;

    out.append(plugin);
  }
  return out;
}

void PhPluginModel::setEnabled(const QString &id, bool enabled) {
  auto *settings = PhSettingsServer::section<PhPluginSettings>();
  if (!settings || !PhEditor::engine().project())
    return;
  // A list from before `enabled` is made into one first, from what the
  // project uses, so this choice lands in it.
  if (settings->isLegacy())
    if (auto *server = pluginServer())
      server->adoptLegacyProject();
  toggle(settings->enabled, id.toStdString(), enabled);
  std::ranges::sort(settings->enabled);
  apply<PhPluginSettings>();
}

void PhPluginModel::setProjectVersion(const QString &id, const QString &range) {
  auto *settings = PhSettingsServer::section<PhPluginSettings>();
  const std::string wanted = range.trimmed().toStdString();
  if (!settings || !PhEditor::engine().project() ||
      settings->versionOf(id.toStdString()) == wanted)
    return;
  if (wanted.empty())
    settings->versions.erase(id.toStdString());
  else
    settings->versions[id.toStdString()] = wanted;
  apply<PhPluginSettings>();
}

bool PhPluginModel::isKeptOffHere(const QString &id) const {
  const auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  return settings && settings->isDisabled(id.toStdString());
}

void PhPluginModel::setKeptOffHere(const QString &id, bool off) {
  auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  if (!settings)
    return;
  toggle(settings->disabled, id.toStdString(), off);
  apply<PhLocalPluginSettings>();
}

bool PhPluginModel::isQuarantined(const QString &id) const {
  const auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  return settings && settings->isQuarantined(id.toStdString());
}

void PhPluginModel::clearQuarantine(const QString &id) {
  auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  if (!settings)
    return;

  toggle(settings->quarantined, id.toStdString(), false);
  apply<PhLocalPluginSettings>();
}

void PhPluginModel::refresh() { emit pluginsChanged(); }

QVariantList PhPluginModel::available() const {
  QVariantList out;
  auto *server = pluginServer();
  for (const PhPluginOffer &offer : _catalog.plugins) {
    QVariantMap plugin;
    plugin["id"] = QString::fromStdString(offer.id);
    plugin["name"] = QString::fromStdString(offer.name);
    plugin["version"] = QString::fromStdString(offer.version);
    plugin["description"] = QString::fromStdString(offer.description);
    plugin["category"] = QString::fromStdString(offer.category);
    plugin["size"] = static_cast<double>(offer.size);
    const PhPluginInfo *info = server ? server->pluginInfo(offer.id) : nullptr;
    plugin["installedVersion"] =
        info ? QString::fromStdString(info->version) : QString();
    out.append(plugin);
  }
  return out;
}

void PhPluginModel::fetchAvailable() {
  if (_catalogState == QStringLiteral("loading"))
    return;
  _catalogState = QStringLiteral("loading");
  _catalogMessage.clear();
  emit availableChanged();

  _catalogWorker = std::jthread([self = QPointer(this)](std::stop_token stop) {
    PhPluginCatalog catalog = phFetchPluginCatalog({}, stop);
    if (stop.stop_requested())
      return;
    post(self, [catalog = std::move(catalog)](PhPluginModel &model) mutable {
      model._catalogState = catalog.succeeded ? QStringLiteral("ready")
                                              : QStringLiteral("failed");
      model._catalogMessage = QString::fromStdString(catalog.message);
      model._catalog = std::move(catalog);
      emit model.availableChanged();
    });
  });
}

void PhPluginModel::installFile(const QString &path) {
  auto *server = pluginServer();
  if (!server || !_installing.isEmpty())
    return;
  const QUrl url(path);
  const QString local = url.isLocalFile() ? url.toLocalFile() : path;
  finishInstall(server->install(local.toStdString()));
}

void PhPluginModel::installAvailable(const QString &id) {
  if (!_installing.isEmpty())
    return;
  const auto offer =
      std::ranges::find(_catalog.plugins, id.toStdString(), &PhPluginOffer::id);
  if (offer == _catalog.plugins.end())
    return;

  _installing = id;
  _installProgress = -1.0;
  _installMessage.clear();
  _installFailed = false;
  emit installChanged();

  _downloadWorker = std::jthread(
      [self = QPointer(this), offer = *offer](std::stop_token stop) {
        // Progress arrives far more often than it can be drawn.
        auto lastPercent = std::make_shared<std::atomic<int>>(-1);
        PhActivity activity("Downloading " + offer.name);
        std::string error;
        const auto file = phDownloadPluginOffer(
            offer, PhFilePath::resolve("cache://plugins/downloads"), error,
            [self, lastPercent, &activity](int64_t received, int64_t total) {
              const int percent =
                  total > 0 ? static_cast<int>(received * 100 / total) : -1;
              if (percent >= 0)
                activity.setPart(percent / 100.0);
              if (lastPercent->exchange(percent) != percent)
                post(self, [percent](PhPluginModel &model) {
                  model._installProgress = percent < 0 ? -1.0 : percent / 100.0;
                  emit model.installChanged();
                });
              return true;
            },
            stop);
        if (stop.stop_requested())
          return;
        post(self, [id = offer.id, file, error](PhPluginModel &model) {
          std::error_code ignored;
          // Cancelled after the download had already finished.
          if (model._installing.toStdString() != id) {
            std::filesystem::remove(file, ignored);
            return;
          }
          PhPluginInstall result;
          if (file.empty()) {
            result.id = id;
            result.message = error;
          } else if (auto *server = pluginServer()) {
            result = server->install(PhFilePath::toUtf8(file));
          }
          if (!file.empty())
            std::filesystem::remove(file, ignored);
          model._installing.clear();
          model.finishInstall(result);
        });
      });
}

void PhPluginModel::cancelInstall() {
  if (_installing.isEmpty())
    return;
  _downloadWorker.request_stop();
  _installing.clear();
  _installMessage = tr("Download cancelled.");
  _installFailed = false;
  emit installChanged();
}

void PhPluginModel::finishInstall(const PhPluginInstall &result) {
  _installMessage = QString::fromStdString(result.message);
  _installFailed = !result.succeeded;
  emit installChanged();
  emit pluginsChanged();
  emit availableChanged();
}
