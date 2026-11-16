#include "settings/PhPluginModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <plugin/PhPluginSettings.hpp>
#include <settings/PhSettingsServer.hpp>

#include <algorithm>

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
  return !PhEditor::engine().getProjectRoot().empty();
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
