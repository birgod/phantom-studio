#include "PhScriptGraphNode.hpp"
#include "PhReflection.hpp"
#include "PhScriptInstance.hpp"

PhTypeInfo *PhScriptGraphNode::getTypeInfo() const {
  if (PhTypeInfo *type = scriptType())
    return type;
  return PhGraphNode::getTypeInfo();
}

bool PhScriptGraphNode::reloadScript() {
  const bool attached = attachScript();
  notifyPropertyChanged();
  return attached;
}

void PhScriptGraphNode::process() { callScript("process"); }

void PhScriptGraphNode::onLoad() {
  if (scriptSource().empty())
    return;
  if (attachScript())
    // The script declares its ports here, once it exists and before the graph
    // starts wiring anything to it.
    callScript("on_load");
}

void PhScriptGraphNode::onUnload() { detachScript(); }

void PhScriptGraphNode::onStart() { callScript("on_start"); }

void PhScriptGraphNode::onUpdate(double deltaTime) {
  const PhVariant args[] = {PhVariant(deltaTime)};
  callScript("on_update", args);
}

PH_REGISTRATION {
  PhType<PhScriptGraphNode>("ScriptGraphNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scripting")
      .property(
          "scriptAsset",
          [](const PhScriptGraphNode &n) { return n.scriptAsset(); },
          [](PhScriptGraphNode &n, PhSharedRef<PhScriptResource> v) {
            n.setScriptAsset(v);
          })
      .property(
          "scriptMode",
          [](const PhScriptGraphNode &n) {
            return static_cast<int>(n.scriptMode());
          },
          [](PhScriptGraphNode &n, int v) {
            n.setScriptMode(static_cast<PhScriptSourceMode>(v));
          })
      .meta(PhMeta::Enum, "ScriptSourceMode")
      .property(
          "scriptCode",
          [](const PhScriptGraphNode &n) { return n.scriptCode(); },
          [](PhScriptGraphNode &n, const std::string &v) {
            n.setScriptCode(v);
          })
      .meta(PhMeta::Widget, "code")
      .property(
          "scriptLanguage",
          [](const PhScriptGraphNode &n) { return n.scriptLanguage(); },
          [](PhScriptGraphNode &n, const std::string &v) {
            n.setScriptLanguage(v);
          })
      .property(
          "scriptClass",
          [](const PhScriptGraphNode &n) { return n.scriptClass(); },
          [](PhScriptGraphNode &n, const std::string &v) {
            n.setScriptClass(v);
          })
      .readonly_property(
          "scriptDiagnostic",
          [](const PhScriptGraphNode &n) { return n.scriptDiagnostic(); })
      // Not a row in the panel: it is shown as a banner on the object
      // (PhSceneObjectDirectoryEntry::error), where an object with no
      // properties left can still say what is wrong. Reflected all the same,
      // so the AI tools and RPC can read it.
      .meta(PhMeta::EditorVisible, false)
      .method("reloadScript", &PhScriptGraphNode::reloadScript);
}
