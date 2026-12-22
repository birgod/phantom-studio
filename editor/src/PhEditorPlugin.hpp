#pragma once

#include "plugin/PhPluginAbi.hpp"
#include "reflection/PhApi.hpp"

#include <QtGlobal>

class PhEditor;

// The editor's half of a plugin, in a library of its own (tier 3 of the editor
// extensions; tiers 1 and 2 need no C++ at all, see PhEditorExtensions).
//
// The engine's module never links Qt, so the runtime and a headless process
// load it without the editor; only the editor maps this one, after every engine
// module is up, and unmaps it before the engine goes down. It contributes
// panels and the models behind them (PhEditor::registerPanel) -- not reflected
// types, which belong to the engine's module.

// Bumped whenever something an editor module or a plugin's QML can see
// changes: PhEditor's API, PhEditorPlugin, the PhantomEditor QML module,
// editor.engine, the [extensions.editor] keys. Must match `api` there.
#define PH_EDITOR_API_EPOCH 2

// Read before anything else in the module, for the reason PhPluginAbi is: a
// module built against another Qt is undefined behaviour, not an error.
extern "C" struct PhEditorPluginAbi {
  int epoch;
  const char *engineVersion;
  const char *qtVersion;
  const char *buildConfig;
  const char *compiler;
};

class PhEditorPlugin {
public:
  PhEditorPlugin() = default;
  virtual ~PhEditorPlugin() = default;

  // The main window is up: panels registered here are realized at once.
  virtual bool initialize(PhEditor &editor) = 0;
  // The panels and workbenches registered in initialize() are gone, and at the
  // end of the editor the main window too; return whatever else the module left
  // with the editor (callbacks, timers) before it is unmapped.
  virtual void finalize() = 0;
};

#define PH_REGISTER_EDITOR_PLUGIN(ClassName)                                   \
  PH_PLUGIN_EXPORT const PhEditorPluginAbi *phantomEditorPluginAbi() {         \
    static const PhEditorPluginAbi abi{PH_EDITOR_API_EPOCH, PH_APP_VERSION,    \
                                       QT_VERSION_STR, PH_BUILD_CONFIG_TAG,    \
                                       PH_COMPILER_TAG};                       \
    return &abi;                                                               \
  }                                                                            \
  PH_PLUGIN_EXPORT PhEditorPlugin *createEditorPlugin() {                      \
    return new ClassName();                                                    \
  }                                                                            \
  PH_PLUGIN_EXPORT void destroyEditorPlugin(PhEditorPlugin *plugin) {          \
    delete plugin;                                                             \
  }
