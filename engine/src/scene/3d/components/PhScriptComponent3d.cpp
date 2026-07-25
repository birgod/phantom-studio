#include "PhScriptComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhScriptResource.hpp"
#include "PhScriptTypes.hpp"
#include "PhScriptingServer.hpp"

struct PhScriptComponent3d::Impl {
  std::string language = "python";
  std::string script;
  PhResourceRef<PhScriptResource> scriptResource;
  bool runOnStart = true;
  bool runOnUpdate = false;
  PhScriptResult lastResult;
};

PhScriptComponent3d::PhScriptComponent3d() : _impl(std::make_unique<Impl>()) {}

PhScriptComponent3d::~PhScriptComponent3d() = default;

const std::string &PhScriptComponent3d::language() const {
  return _impl->language;
}

void PhScriptComponent3d::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

const std::string &PhScriptComponent3d::script() const { return _impl->script; }

void PhScriptComponent3d::setScript(const std::string &script) {
  if (_impl->script == script)
    return;
  _impl->script = script;
  notifyPropertyChanged("script");
}

PhSharedRef<PhScriptResource> PhScriptComponent3d::scriptResource() const {
  return _impl->scriptResource.shared();
}

void PhScriptComponent3d::setScriptResource(
    PhSharedRef<PhScriptResource> resource) {
  if (_impl->scriptResource.shared() == resource.shared())
    return;
  _impl->scriptResource.set(resource.shared());
  notifyPropertyChanged("scriptResource");
}

bool PhScriptComponent3d::runOnStart() const { return _impl->runOnStart; }

void PhScriptComponent3d::setRunOnStart(bool run) {
  if (_impl->runOnStart == run)
    return;
  _impl->runOnStart = run;
  notifyPropertyChanged("runOnStart");
}

bool PhScriptComponent3d::runOnUpdate() const { return _impl->runOnUpdate; }

void PhScriptComponent3d::setRunOnUpdate(bool run) {
  if (_impl->runOnUpdate == run)
    return;
  _impl->runOnUpdate = run;
  notifyPropertyChanged("runOnUpdate");
}

bool PhScriptComponent3d::lastSuccess() const {
  return _impl->lastResult.success;
}

const PhVariant &PhScriptComponent3d::lastValue() const {
  return _impl->lastResult.value;
}

const std::string &PhScriptComponent3d::lastOutput() const {
  return _impl->lastResult.output;
}

const std::string &PhScriptComponent3d::lastError() const {
  return _impl->lastResult.error;
}

const std::string &PhScriptComponent3d::lastDiagnostic() const {
  return _impl->lastResult.diagnostic;
}

bool PhScriptComponent3d::executeWithDelta(double deltaTime) {
  std::string code = _impl->script;
  std::string lang = _impl->language;
  PhScriptContext context;
  context.setValue("self", this);
  context.setValue("node", getNode());
  context.setValue("componentId", getId());
  context.setValue("componentName", getName());
  context.setValue("componentType", "PhScriptComponent3d");
  context.setValue("deltaTime", deltaTime);
  context.setValue("runOnStart", _impl->runOnStart);
  context.setValue("runOnUpdate", _impl->runOnUpdate);
  if (auto *node = getNode()) {
    context.setValue("nodeId", node->getId());
    context.setValue("nodeName", node->getName());
  }
  if (auto *resource = _impl->scriptResource.get()) {
    if (!resource->isLoaded())
      resource->load();
    if (!resource->code().empty()) {
      code = resource->code();
      lang = resource->language();
      context.setValue("resourceId", resource->getId());
    }
  }
  if (code.empty()) {
    _impl->lastResult = PhScriptResult::ok();
    notifyPropertyChanged("lastSuccess");
    notifyPropertyChanged("lastValue");
    notifyPropertyChanged("lastOutput");
    notifyPropertyChanged("lastError");
    notifyPropertyChanged("lastDiagnostic");
    return true;
  }

  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!server) {
    _impl->lastResult =
        PhScriptResult::fail("PhScriptingServer is not available");
    notifyPropertyChanged("lastSuccess");
    notifyPropertyChanged("lastValue");
    notifyPropertyChanged("lastOutput");
    notifyPropertyChanged("lastError");
    notifyPropertyChanged("lastDiagnostic");
    return false;
  }

  context.setValue("language", lang);
  _impl->lastResult = server->runStringWithContext(code, lang, context);
  notifyPropertyChanged("lastSuccess");
  notifyPropertyChanged("lastValue");
  notifyPropertyChanged("lastOutput");
  notifyPropertyChanged("lastError");
  notifyPropertyChanged("lastDiagnostic");
  return _impl->lastResult.success;
}

bool PhScriptComponent3d::execute() { return executeWithDelta(0.0); }

void PhScriptComponent3d::onLoad() { _impl->scriptResource.setActive(true); }

void PhScriptComponent3d::onUnload() { _impl->scriptResource.setActive(false); }

void PhScriptComponent3d::onStart() {
  if (_impl->runOnStart)
    execute();
}

void PhScriptComponent3d::onUpdate(double deltaTime) {
  if (_impl->runOnUpdate)
    executeWithDelta(deltaTime);
}

PH_REGISTRATION {
  PhType<PhScriptComponent3d>("PhScriptComponent3d")
      .module("Phantom.Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "3D")
      .property(
          "language", [](const PhScriptComponent3d &c) { return c.language(); },
          [](PhScriptComponent3d &c, const std::string &v) {
            c.setLanguage(v);
          })
      .property(
          "script", [](const PhScriptComponent3d &c) { return c.script(); },
          [](PhScriptComponent3d &c, const std::string &v) { c.setScript(v); })
      .property("scriptResource", &PhScriptComponent3d::scriptResource,
                &PhScriptComponent3d::setScriptResource)
      .property("runOnStart", &PhScriptComponent3d::runOnStart,
                &PhScriptComponent3d::setRunOnStart)
      .property("runOnUpdate", &PhScriptComponent3d::runOnUpdate,
                &PhScriptComponent3d::setRunOnUpdate)
      .readonly_property("lastSuccess", &PhScriptComponent3d::lastSuccess)
      .readonly_property("lastValue", &PhScriptComponent3d::lastValue)
      .readonly_property("lastOutput", &PhScriptComponent3d::lastOutput)
      .readonly_property("lastError", &PhScriptComponent3d::lastError)
      .readonly_property("lastDiagnostic", &PhScriptComponent3d::lastDiagnostic)
      .method("execute", &PhScriptComponent3d::execute);
}
