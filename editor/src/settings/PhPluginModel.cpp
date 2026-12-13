#include "settings/PhPluginModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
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

PhSettingsServer *settingsServer() {
  return PhEditor::engine().findSubsystem<PhSettingsServer>();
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

PhPluginModel::PhPluginModel(QObject *parent) : QObject(parent) {}

PhPluginModel::~PhPluginModel() = default;

bool PhPluginModel::projectOpen() const {
  return PhEditor::engine().getProject() != nullptr;
}

QVariantList PhPluginModel::plugins() const {
  QVariantList out;
  auto *server = pluginServer();
  if (!server)
    return out;

  for (const PhPluginInfo &info : server->plugins()) {
    QVariantMap plugin;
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
    plugin["bundleDir"] = QString::fromStdString(info.bundleDir);
    plugin["icon"] = info.icon.empty()
                         ? QString()
                         : QString::fromStdString("file://" + info.icon);
    plugin["locallyOverridden"] = localOverride(plugin["id"].toString()) != 0;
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
  auto *server = pluginServer();
  if (!settings || !server)
    return;

  const std::string key = id.toStdString();
  toggle(settings->disabled, key, !enabled);
  if (auto *sections = settingsServer())
    sections->saveScope(PhSettingsScope::Project);

  // Enabling is live: every subsystem is up by now, which is exactly the
  // condition PhPlugin::initialize() is written against. Disabling is not --
  // a mapped module's types are in the registry and objects may be using them.
  if (enabled && !server->isLoaded(key)) {
    server->loadDiscoveredPlugins();
    server->initializePlugins();
  }
  if (!enabled && server->isLoaded(key))
    _restartRequired = true;

  emit pluginsChanged();
}

int PhPluginModel::localOverride(const QString &id) const {
  const auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  return settings ? settings->overrideFor(id.toStdString()) : 0;
}

void PhPluginModel::setLocalOverride(const QString &id, int override) {
  auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  if (!settings)
    return;

  const std::string key = id.toStdString();
  toggle(settings->disabled, key, override < 0);
  toggle(settings->enabled, key, override > 0);
  if (auto *sections = settingsServer())
    sections->saveScope(PhSettingsScope::User);

  auto *server = pluginServer();
  if (server && override < 0 && server->isLoaded(key))
    _restartRequired = true;

  emit pluginsChanged();
}

bool PhPluginModel::isQuarantined(const QString &id) const {
  const auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  return settings && settings->isQuarantined(id.toStdString());
}

void PhPluginModel::clearQuarantine(const QString &id) {
  auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  if (!settings)
    return;

  const std::string key = id.toStdString();
  auto it = std::ranges::find(settings->quarantined, key);
  if (it == settings->quarantined.end())
    return;
  settings->quarantined.erase(it);

  if (auto *sections = settingsServer())
    sections->saveScope(PhSettingsScope::User);
  // The plugin is not mapped in this process, so trying again means starting
  // again -- the same asymmetry as disabling one.
  _restartRequired = true;
  emit pluginsChanged();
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
        std::string error;
        const auto file = phDownloadPluginOffer(
            offer, PhFilePath::resolve("cache://plugins/downloads"), error,
            [self, lastPercent](int64_t received, int64_t total) {
              const int percent =
                  total > 0 ? static_cast<int>(received * 100 / total) : -1;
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
  if (result.restartRequired)
    _restartRequired = true;
  emit installChanged();
  emit pluginsChanged();
  emit availableChanged();
}
