#pragma once

#include "PhEditor.hpp"

#include <QString>
#include <QVariantList>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class PhEditorPlugin;
class QLibrary;

// What plugins add to the editor, read from each active plugin's
// [extensions.editor] table:
//
//   [extensions.editor]
//   api = "2"                                       # PH_EDITOR_API_EPOCH
//   panels = [{ id = "foo", title = "Foo", qml = "qml/FooPanel.qml",
//               area = "Right", icon = "tool" }]
//   workbenches = [{ id = "bar", title = "Bar", qml = "qml/Bar.qml",
//                    icon = "tool", needsProject = true }]
//   widgets = { fooPicker = "qml/FooPicker.qml" }   # PhMeta::Widget names
//   module.linux-x64 = "bin/linux-x64/libPhantomFoo.Editor.so"
//
// Three tiers, and most plugins need only the first: reflection metadata the
// editor draws by itself (no table at all); QML from the bundle that reaches
// the engine through editor.engine and imports PhantomEditor (panels,
// workbenches, widgets, a settings page); a C++ editor module (PhEditorPlugin)
// for what QML cannot.
//
// Paths are bundle-relative. Read after the main window is there, and as a
// plugin turned on later starts. A plugin the project stops using takes all of
// it back as it is unloaded (PhPluginServer::stopping). One that runs on unused
// (PhPluginServer::isSetAside) keeps its module and its widgets, which what a
// scene has of it is still edited with, and has its panels and workbenches
// taken off the window until it is used again.
class PhEditorExtensions {
public:
  PhEditorExtensions();
  ~PhEditorExtensions();

  // Every active plugin's [extensions.editor], now and as more start.
  void load(PhEditor &editor);
  // One plugin's, given its table as TOML text (what load() reads from the
  // plugin server).
  void loadPlugin(PhEditor &editor, const std::string &plugin,
                  const std::string &name, const std::string &bundleDir,
                  const std::string &table);
  // Everything one plugin gave, before the plugin itself goes.
  void unloadPlugin(PhEditor &editor, const std::string &plugin);
  // Its panels and workbenches on the window, or off it.
  void showViews(PhEditor &editor, const std::string &plugin, bool shown);
  // Before the engine goes down: each module's finalize, then its unmapping.
  void unload();

  // The QML file a plugin gave for a PhMeta::Widget name, as a URL; empty
  // when no plugin did (the editor's own widgets are not in this table).
  QString widgetUrl(const QString &name) const;
  // A PhMeta::SettingsPage as the settings window loads it: relative to the
  // bundle of the plugin that registered the section, and as given (one of
  // the editor's own pages) for the engine's sections.
  QString settingsPageUrl(const std::string &typeName,
                          const QString &page) const;

  // [{ plugin, kind: "panel"|"workbench"|"widget"|"module", name, source,
  //    error }] --
  // what each plugin contributed, and why something it asked for is not there.
  QVariantList contributions() const;

private:
  struct Module {
    std::string plugin;
    std::unique_ptr<QLibrary> library;
    PhEditorPlugin *instance = nullptr;
    void (*destroy)(PhEditorPlugin *) = nullptr;
  };

  // The panels and workbenches a plugin gave, from its table and its module.
  struct Views {
    std::vector<PhPanelDescriptor> panels;
    std::vector<PhWorkbenchDescriptor> workbenches;
    bool shown = true;
  };

  void loadStarted(PhEditor &editor);
  void loadModule(PhEditor &editor, const std::string &plugin,
                  const std::string &path);
  void note(const std::string &plugin, const char *kind,
            const std::string &name, const std::string &source,
            const std::string &error = {});

  void unloadModule(Module &module);

  uint64_t _pluginsCallback = 0;
  uint64_t _stoppingCallback = 0;
  // The plugins already read.
  std::set<std::string> _read;
  std::map<QString, QString> _widgets;
  // Widget name -> the plugin that gave it.
  std::map<QString, std::string> _widgetOwners;
  std::map<std::string, Views> _views;
  // Of the plugin being loaded.
  Views *_receiving = nullptr;
  std::vector<Module> _modules;
  QVariantList _contributions;
};
