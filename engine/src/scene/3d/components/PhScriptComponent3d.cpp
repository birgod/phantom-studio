#include "PhScriptComponent3d.hpp"
#include "PhReflection.hpp"
#include "PhScriptInstance.hpp"

PhTypeInfo *PhScriptComponent3d::getTypeInfo() const {
  // Before a class is attached this is an ordinary component; afterwards it is
  // the script's type, and everything reflection-driven follows.
  if (PhTypeInfo *type = scriptType())
    return type;
  return PhComponent3d::getTypeInfo();
}

bool PhScriptComponent3d::reloadScript() {
  // Only the class binding, unless something is already running: pointing an
  // object at a different script must not start executing it.
  const bool attached =
      scriptInstance() ? attachScript() : resolveScriptClass();
  // The type changed, so anything showing this component has to look again.
  notifyPropertyChanged();
  return attached;
}

// The class only. Loading a scene must not execute anything: the object needs
// its type and its exported properties to be shown and saved, and neither of
// those requires a running script.
void PhScriptComponent3d::onLoad() {
  if (!scriptSource().empty())
    resolveScriptClass();
}

void PhScriptComponent3d::onUnload() { detachScript(); }

// Where the script first runs.
void PhScriptComponent3d::onStart() {
  attachScript();
  callScript("on_start");
}

void PhScriptComponent3d::onStop() {
  callScript("on_stop");
  // Back to an editable object. The authored values stay on the host, so
  // whatever the script did to them while running is discarded -- which is what
  // makes playing a scene non-destructive.
  releaseScriptInstance();
}

void PhScriptComponent3d::onUpdate(double deltaTime) {
  const PhVariant args[] = {PhVariant(deltaTime)};
  callScript("on_update", args);
}

// The five source properties and the diagnostic come from the PhScriptHost
// mixin, which is not a reflected base, so they are declared through lambdas.
PH_REGISTRATION {
  PhType<PhScriptComponent3d>("ScriptComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "3D")
      .property(
          "scriptAsset",
          [](const PhScriptComponent3d &c) { return c.scriptAsset(); },
          [](PhScriptComponent3d &c, PhSharedRef<PhScriptResource> v) {
            c.setScriptAsset(v);
          })
      .property(
          "scriptMode",
          [](const PhScriptComponent3d &c) {
            return static_cast<int>(c.scriptMode());
          },
          [](PhScriptComponent3d &c, int v) {
            c.setScriptMode(static_cast<PhScriptSourceMode>(v));
          })
      .meta(PhMeta::Enum, "ScriptSourceMode")
      .property(
          "scriptCode",
          [](const PhScriptComponent3d &c) { return c.scriptCode(); },
          [](PhScriptComponent3d &c, const std::string &v) {
            c.setScriptCode(v);
          })
      .meta(PhMeta::Widget, "code")
      .property(
          "scriptLanguage",
          [](const PhScriptComponent3d &c) { return c.scriptLanguage(); },
          [](PhScriptComponent3d &c, const std::string &v) {
            c.setScriptLanguage(v);
          })
      .property(
          "scriptClass",
          [](const PhScriptComponent3d &c) { return c.scriptClass(); },
          [](PhScriptComponent3d &c, const std::string &v) {
            c.setScriptClass(v);
          })
      .readonly_property(
          "scriptDiagnostic",
          [](const PhScriptComponent3d &c) { return c.scriptDiagnostic(); })
      // Not a row in the panel: the panel shows it as a banner on the
      // component (PhSceneObjectDirectoryEntry::error), where a component with
      // no properties left can still say what is wrong. Reflected all the same,
      // so the AI tools and RPC can read it.
      .meta(PhMeta::EditorVisible, false)
      .method("reloadScript", &PhScriptComponent3d::reloadScript);
}
