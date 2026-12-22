#include "PhEditorExtensions.hpp"

#include "PhEditorPlugin.hpp"
#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhRegistrationBlock.hpp>
#include <serialization/PhArchive.hpp>

#include <QLibrary>
#include <QUrl>
#include <filesystem>
#include <iterator>
#include <utility>

namespace {

PhPluginServer *pluginServer() {
  return PhEditor::engine().findSubsystem<PhPluginServer>();
}

QString fileUrl(const std::string &bundle, const std::string &relative) {
  return QUrl::fromLocalFile(
             QString::fromStdString((std::filesystem::path(bundle) / relative)
                                        .lexically_normal()
                                        .string()))
      .toString();
}

// Whose its registrations are: the plugin's own library goes at another time.
std::string ownerOf(const std::string &plugin) { return plugin + "/Editor"; }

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
  loadStarted(editor);
  _pluginsCallback = plugins->changed().connect(
      [this, &editor](const PhPluginsChangedEvent &) { loadStarted(editor); });
  _stoppingCallback = plugins->stopping().connect(
      [this, &editor](const PhPluginsStoppingEvent &event) {
        for (const auto &plugin : event.plugins)
          unloadPlugin(editor, plugin);
      });
}

void PhEditorExtensions::loadStarted(PhEditor &editor) {
  auto *plugins = pluginServer();
  // A copy: a plugin's editor module may turn another on.
  for (const PhPluginInfo info : plugins->plugins())
    if (info.isActive() && _read.insert(info.id).second)
      if (const std::string text = plugins->extension(info.id, "editor");
          !text.empty())
        loadPlugin(editor, info.id, info.name, info.bundleDir, text);
  for (const auto &[plugin, views] : _views)
    showViews(editor, plugin, !plugins->isSetAside(plugin));
}

void PhEditorExtensions::loadPlugin(PhEditor &editor, const std::string &plugin,
                                    const std::string &name,
                                    const std::string &bundleDir,
                                    const std::string &text) {
  bool ok = false;
  std::string error;
  const PhArchive table =
      PhArchive::parse(text, PhArchive::Format::TOML, &ok, &error);
  if (!ok) {
    note(plugin, "extensions", "editor", "", error);
    return;
  }
  const std::string api = table.value("api", "");
  if (api != std::to_string(PH_EDITOR_API_EPOCH)) {
    note(plugin, "extensions", "editor", "",
         "built for editor API '" + api + "', this editor has '" +
             std::to_string(PH_EDITOR_API_EPOCH) + "'");
    return;
  }
  const std::filesystem::path bundle = std::filesystem::path(bundleDir);

  // Its module's as well as the table's.
  Views &views = _views[plugin];
  // A module may turn another plugin on, whose views are not this one's.
  Views *const outer = std::exchange(_receiving, &views);
  QObject listening;
  QObject::connect(&editor, &PhEditor::panelRegistered, &listening,
                   [&](const PhPanelDescriptor &panel) {
                     if (_receiving == &views)
                       views.panels.push_back(panel);
                   });
  QObject::connect(&editor, &PhEditor::workbenchRegistered, &listening,
                   [&](const PhWorkbenchDescriptor &workbench) {
                     if (_receiving == &views)
                       views.workbenches.push_back(workbench);
                   });
  for (const PhArchive &panel : table["panels"].elements()) {
    if (!panel.isObject())
      continue;
    const std::string qml = panel.value("qml", "");
    PhPanelDescriptor desc;
    desc.id = QString::fromStdString(plugin + "." + panel.value("id", qml));
    desc.title = QString::fromStdString(panel.value("title", name));
    desc.icon = QString::fromStdString(panel.value("icon", ""));
    desc.area = areaOf(panel.value("area", "Right"));
    desc.qmlUrl = fileUrl(bundleDir, qml);
    if (qml.empty() || !std::filesystem::exists(bundle / qml)) {
      note(plugin, "panel", desc.id.toStdString(), qml, "no such file");
      continue;
    }
    note(plugin, "panel", desc.id.toStdString(), qml);
    editor.registerPanel(desc);
  }

  for (const PhArchive &workbench : table["workbenches"].elements()) {
    if (!workbench.isObject())
      continue;
    const std::string qml = workbench.value("qml", "");
    PhWorkbenchDescriptor desc;
    desc.id = QString::fromStdString(plugin + "." + workbench.value("id", qml));
    desc.title = QString::fromStdString(workbench.value("title", name));
    desc.icon = QString::fromStdString(workbench.value("icon", ""));
    desc.needsProject = workbench.value("needsProject", true);
    desc.qmlUrl = fileUrl(bundleDir, qml);
    if (qml.empty() || !std::filesystem::exists(bundle / qml)) {
      note(plugin, "workbench", desc.id.toStdString(), qml, "no such file");
      continue;
    }
    note(plugin, "workbench", desc.id.toStdString(), qml);
    editor.registerWorkbench(desc);
  }

  if (const PhArchive &widgets = table["widgets"]; widgets.isObject())
    for (const auto &[widget, file] : widgets.members()) {
      const std::string qml = file.asString();
      const QString name = QString::fromStdString(widget);
      if (qml.empty() || !std::filesystem::exists(bundle / qml))
        note(plugin, "widget", widget, qml, "no such file");
      else if (_widgets.count(name))
        note(plugin, "widget", widget, qml,
             "another plugin already gave this widget");
      else {
        _widgets[name] = fileUrl(bundleDir, qml);
        _widgetOwners[name] = plugin;
        note(plugin, "widget", widget, qml);
      }
    }

  if (const PhArchive &path = table["module"][PhPluginManifest::platformTag()];
      path.isString())
    loadModule(editor, plugin, (bundle / path.asString()).string());
  _receiving = outer;
}

void PhEditorExtensions::loadModule(PhEditor &editor, const std::string &plugin,
                                    const std::string &path) {
  Module module;
  module.plugin = plugin;
  module.library = std::make_unique<QLibrary>(QString::fromStdString(path));
  const std::string owner = ownerOf(plugin);
  bool loaded = false;
  {
    // Kept until the module is known to fit, as the plugin server does.
    PhRegistrationBlock::Scope scope(owner);
    loaded = module.library->load();
  }
  if (!loaded) {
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

  if (const std::string taken = PhRegistrationBlock::run(owner);
      !taken.empty()) {
    note(plugin, "module", path, path, taken);
    module.library->unload();
    return;
  }
  module.instance = createFn();
  if (!module.instance || !module.instance->initialize(editor)) {
    note(plugin, "module", path, path, "initialize() failed");
    if (module.instance)
      module.destroy(module.instance);
    PhRegistrationBlock::withdraw(owner);
    module.library->unload();
    return;
  }
  note(plugin, "module", path, path);
  _modules.push_back(std::move(module));
}

void PhEditorExtensions::unloadModule(Module &module) {
  module.instance->finalize();
  module.destroy(module.instance);
  PhRegistrationBlock::withdraw(ownerOf(module.plugin));
  module.library->unload();
}

void PhEditorExtensions::showViews(PhEditor &editor, const std::string &plugin,
                                   bool shown) {
  const auto it = _views.find(plugin);
  if (it == _views.end() || std::exchange(it->second.shown, shown) == shown)
    return;
  const Views &views = it->second;
  for (const auto &panel : views.panels)
    shown ? editor.registerPanel(panel) : editor.withdrawPanel(panel);
  for (const auto &workbench : views.workbenches)
    shown ? editor.registerWorkbench(workbench)
          : editor.withdrawWorkbench(workbench);
}

void PhEditorExtensions::unloadPlugin(PhEditor &editor,
                                      const std::string &plugin) {
  // Before the module: what is behind them may be its.
  showViews(editor, plugin, false);
  _views.erase(plugin);
  for (auto it = _modules.rbegin(); it != _modules.rend();) {
    if (it->plugin != plugin) {
      ++it;
      continue;
    }
    unloadModule(*it);
    it = std::make_reverse_iterator(_modules.erase(std::next(it).base()));
  }
  std::erase_if(_widgetOwners, [&](const auto &entry) {
    if (entry.second != plugin)
      return false;
    _widgets.erase(entry.first);
    return true;
  });
  _contributions.removeIf([&](const QVariant &entry) {
    return entry.toMap().value("plugin").toString() ==
           QString::fromStdString(plugin);
  });
  // Read again if it is used again.
  _read.erase(plugin);
}

void PhEditorExtensions::unload() {
  if (auto *plugins = pluginServer()) {
    if (_pluginsCallback != 0)
      plugins->changed().disconnect(_pluginsCallback);
    if (_stoppingCallback != 0)
      plugins->stopping().disconnect(_stoppingCallback);
  }
  _pluginsCallback = 0;
  _stoppingCallback = 0;
  for (auto it = _modules.rbegin(); it != _modules.rend(); ++it)
    unloadModule(*it);
  _modules.clear();
  _widgets.clear();
  _widgetOwners.clear();
  _views.clear();
  _read.clear();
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
