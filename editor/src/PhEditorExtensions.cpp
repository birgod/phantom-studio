#include "PhEditorExtensions.hpp"

#include "PhEditor.hpp"
#include "PhEditorPlugin.hpp"
#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <plugin/PhPluginServer.hpp>

#include <QLibrary>
#include <QUrl>
#include <filesystem>

#include <toml++/toml.hpp>

namespace {

PhPluginServer *pluginServer() {
  return PhEngine::getInstance().getSubsystem<PhPluginServer>();
}

QString fileUrl(const std::string &bundle, const std::string &relative) {
  return QUrl::fromLocalFile(
             QString::fromStdString((std::filesystem::path(bundle) / relative)
                                        .lexically_normal()
                                        .string()))
      .toString();
}

PhPanelDescriptor::Area areaOf(const std::string &name) {
  if (name == "Left")
    return PhPanelDescriptor::Area::Left;
  if (name == "Bottom")
    return PhPanelDescriptor::Area::Bottom;
  if (name == "Center")
    return PhPanelDescriptor::Area::Center;
  return PhPanelDescriptor::Area::Right;
}

} // namespace

PhEditorExtensions::PhEditorExtensions() = default;

PhEditorExtensions::~PhEditorExtensions() { unload(); }

void PhEditorExtensions::note(const std::string &plugin, const char *kind,
                              const std::string &name,
                              const std::string &source,
                              const std::string &error) {
  _contributions.append(QVariantMap{
      {"plugin", QString::fromStdString(plugin)},
      {"kind", QString::fromUtf8(kind)},
      {"name", QString::fromStdString(name)},
      {"source", QString::fromStdString(source)},
      {"error", QString::fromStdString(error)},
  });
  if (!error.empty())
    PH_LOG_WARN("Plugin '{}' {} '{}': {}", plugin, kind, name, error);
}

void PhEditorExtensions::load(PhEditor &editor) {
  auto *plugins = pluginServer();
  if (!plugins)
    return;
  for (const PhPluginInfo &info : plugins->plugins())
    if (info.isActive())
      if (const std::string text = plugins->extension(info.id, "editor");
          !text.empty())
        loadPlugin(editor, info.id, info.name, info.bundleDir, text);
}

void PhEditorExtensions::loadPlugin(PhEditor &editor, const std::string &plugin,
                                    const std::string &name,
                                    const std::string &bundleDir,
                                    const std::string &text) {
  toml::table table;
  try {
    table = toml::parse(text);
  } catch (const toml::parse_error &e) {
    note(plugin, "extensions", "editor", "", e.what());
    return;
  }
  const std::string api = table["api"].value_or(std::string());
  if (api != std::to_string(PH_EDITOR_API_EPOCH)) {
    note(plugin, "extensions", "editor", "",
         "built for editor API '" + api + "', this editor has '" +
             std::to_string(PH_EDITOR_API_EPOCH) + "'");
    return;
  }
  const std::filesystem::path bundle = std::filesystem::path(bundleDir);

  if (const auto *panels = table["panels"].as_array())
    for (const auto &each : *panels) {
      const auto *panel = each.as_table();
      if (!panel)
        continue;
      const std::string qml = (*panel)["qml"].value_or(std::string());
      PhPanelDescriptor desc;
      desc.id =
          QString::fromStdString(plugin + "." + (*panel)["id"].value_or(qml));
      desc.title = QString::fromStdString((*panel)["title"].value_or(name));
      desc.icon = QString::fromStdString((*panel)["icon"].value_or(""));
      desc.area = areaOf((*panel)["area"].value_or(std::string("Right")));
      desc.qmlUrl = fileUrl(bundleDir, qml);
      if (qml.empty() || !std::filesystem::exists(bundle / qml)) {
        note(plugin, "panel", desc.id.toStdString(), qml, "no such file");
        continue;
      }
      note(plugin, "panel", desc.id.toStdString(), qml);
      editor.registerPanel(desc);
    }

  if (const auto *widgets = table["widgets"].as_table())
    for (const auto &[key, file] : *widgets) {
      const std::string widget(key.str());
      const std::string qml = file.value_or(std::string());
      const QString name = QString::fromStdString(widget);
      if (qml.empty() || !std::filesystem::exists(bundle / qml))
        note(plugin, "widget", widget, qml, "no such file");
      else if (_widgets.count(name))
        note(plugin, "widget", widget, qml,
             "another plugin already gave this widget");
      else {
        _widgets[name] = fileUrl(bundleDir, qml);
        note(plugin, "widget", widget, qml);
      }
    }

  if (const auto *modules = table["module"].as_table())
    if (const auto path =
            (*modules)[PhPluginManifest::platformTag()].value<std::string>())
      loadModule(editor, plugin, (bundle / *path).string());
}

void PhEditorExtensions::loadModule(PhEditor &editor, const std::string &plugin,
                                    const std::string &path) {
  Module module;
  module.plugin = plugin;
  module.library = std::make_unique<QLibrary>(QString::fromStdString(path));
  if (!module.library->load()) {
    note(plugin, "module", path, path,
         module.library->errorString().toStdString());
    return;
  }

  using AbiFn = const PhEditorPluginAbi *(*)();
  using CreateFn = PhEditorPlugin *(*)();
  using DestroyFn = void (*)(PhEditorPlugin *);
  auto abiFn = reinterpret_cast<AbiFn>(
      module.library->resolve("phantomEditorPluginAbi"));
  auto createFn =
      reinterpret_cast<CreateFn>(module.library->resolve("createEditorPlugin"));
  module.destroy = reinterpret_cast<DestroyFn>(
      module.library->resolve("destroyEditorPlugin"));
  const PhEditorPluginAbi *abi = abiFn ? abiFn() : nullptr;
  std::string refusal;
  if (!abi || !createFn || !module.destroy)
    refusal = "exports no PH_REGISTER_EDITOR_PLUGIN";
  else if (abi->epoch != PH_EDITOR_API_EPOCH ||
           std::string(abi->qtVersion) != QT_VERSION_STR ||
           std::string(abi->buildConfig) != PH_BUILD_CONFIG_TAG ||
           std::string(abi->compiler) != PH_COMPILER_TAG)
    refusal = std::string("built for editor API ") +
              std::to_string(abi->epoch) + ", Qt " + abi->qtVersion + ", " +
              abi->buildConfig + ", " + abi->compiler + "; this editor is " +
              std::to_string(PH_EDITOR_API_EPOCH) +
              ", Qt " QT_VERSION_STR ", " + PH_BUILD_CONFIG_TAG + ", " +
              PH_COMPILER_TAG;
  if (!refusal.empty()) {
    note(plugin, "module", path, path, refusal);
    module.library->unload();
    return;
  }

  module.instance = createFn();
  if (!module.instance || !module.instance->initialize(editor)) {
    note(plugin, "module", path, path, "initialize() failed");
    if (module.instance)
      module.destroy(module.instance);
    module.library->unload();
    return;
  }
  note(plugin, "module", path, path);
  _modules.push_back(std::move(module));
}

void PhEditorExtensions::unload() {
  for (auto it = _modules.rbegin(); it != _modules.rend(); ++it) {
    it->instance->finalize();
    it->destroy(it->instance);
    it->library->unload();
  }
  _modules.clear();
  _widgets.clear();
}

QString PhEditorExtensions::widgetUrl(const QString &name) const {
  const auto it = _widgets.find(name);
  return it == _widgets.end() ? QString() : it->second;
}

QString PhEditorExtensions::settingsPageUrl(const std::string &typeName,
                                            const QString &page) const {
  auto *plugins = pluginServer();
  if (page.isEmpty() || !plugins)
    return page;
  const std::string plugin = plugins->pluginForType(typeName);
  if (plugin.empty())
    return page;
  return fileUrl(plugins->bundleDir(plugin), page.toStdString());
}

QVariantList PhEditorExtensions::contributions() const {
  return _contributions;
}
