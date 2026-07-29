#include "PhScriptComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhScriptInstance.hpp"

struct PhScriptComponent3d::Impl {
  PhScriptSourceMode mode = PhScriptSourceMode::Asset;
  PhResourceRef<PhScriptResource> asset;
  std::string code;
  std::string language;
  std::string className;
};

PhScriptComponent3d::PhScriptComponent3d() : _impl(std::make_unique<Impl>()) {}

PhScriptComponent3d::~PhScriptComponent3d() = default;

PhTypeInfo *PhScriptComponent3d::getTypeInfo() const {
  // Before a class is attached this is an ordinary component; afterwards it is
  // the script's type, and everything reflection-driven follows.
  if (PhTypeInfo *type = scriptType())
    return type;
  return PhComponent3d::getTypeInfo();
}

PhSharedRef<PhScriptResource> PhScriptComponent3d::scriptAsset() const {
  return _impl->asset.shared();
}

void PhScriptComponent3d::setScriptAsset(PhSharedRef<PhScriptResource> asset) {
  if (_impl->asset.shared() == asset.shared())
    return;
  _impl->asset.set(asset.shared());
  syncSource();
  notifyPropertyChanged("scriptAsset");
}

PhScriptSourceMode PhScriptComponent3d::scriptMode() const {
  return _impl->mode;
}

void PhScriptComponent3d::setScriptMode(PhScriptSourceMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  syncSource();
  notifyPropertyChanged("scriptMode");
}

const std::string &PhScriptComponent3d::scriptCode() const {
  return _impl->code;
}

void PhScriptComponent3d::setScriptCode(const std::string &code) {
  if (_impl->code == code)
    return;
  _impl->code = code;
  syncSource();
  notifyPropertyChanged("scriptCode");
}

const std::string &PhScriptComponent3d::scriptLanguage() const {
  return _impl->language;
}

void PhScriptComponent3d::setScriptLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  syncSource();
  notifyPropertyChanged("scriptLanguage");
}

const std::string &PhScriptComponent3d::scriptClass() const {
  return _impl->className;
}

void PhScriptComponent3d::setScriptClass(const std::string &className) {
  if (_impl->className == className)
    return;
  _impl->className = className;
  syncSource();
  notifyPropertyChanged("scriptClass");
}

void PhScriptComponent3d::syncSource() {
  PhScriptSource source;
  source.mode = _impl->mode;
  source.asset.set(_impl->asset.shared());
  source.code = _impl->code;
  source.language = _impl->language;
  source.className = _impl->className;
  setScriptSource(std::move(source));
}

bool PhScriptComponent3d::reloadScript() {
  syncSource();
  const bool attached = attachScript();
  // The type changed, so anything showing this component has to look again.
  notifyPropertyChanged();
  return attached;
}

void PhScriptComponent3d::onLoad() {
  _impl->asset.setActive(true);
  syncSource();
  if (!scriptSource().empty())
    attachScript();
}

void PhScriptComponent3d::onUnload() {
  detachScript();
  _impl->asset.setActive(false);
}

void PhScriptComponent3d::onStart() { callScript("on_start"); }

void PhScriptComponent3d::onUpdate(double deltaTime) {
  const PhVariant args[] = {PhVariant(deltaTime)};
  callScript("on_update", args);
}

PH_REGISTRATION {
  PhType<PhScriptComponent3d>("PhScriptComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "3D")
      .property("scriptAsset", &PhScriptComponent3d::scriptAsset,
                &PhScriptComponent3d::setScriptAsset)
      .property("scriptMode", &PhScriptComponent3d::scriptMode,
                &PhScriptComponent3d::setScriptMode)
      .property("scriptCode", &PhScriptComponent3d::scriptCode,
                &PhScriptComponent3d::setScriptCode)
      .meta(PhMeta::Widget, "code")
      .property("scriptLanguage", &PhScriptComponent3d::scriptLanguage,
                &PhScriptComponent3d::setScriptLanguage)
      .property("scriptClass", &PhScriptComponent3d::scriptClass,
                &PhScriptComponent3d::setScriptClass)
      // Reached through a lambda: it comes from the PhScriptHost mixin, which
      // is not a reflected base.
      .readonly_property("scriptDiagnostic",
                         [](const PhScriptComponent3d &c) {
                           return c.scriptDiagnostic();
                         })
      .method("reloadScript", &PhScriptComponent3d::reloadScript);
}
