#include "PhScriptComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhScriptResource.hpp"
#include "PhScriptTypes.hpp"
#include "PhScriptingServer.hpp"

struct PhScriptComponent2d::Impl {
  std::string language = "python";
  std::string script;
  PhResourceRef<PhScriptResource> scriptResource;
  bool runOnStart = true;
  bool runOnUpdate = false;
  PhScriptResult lastResult;
};

PhScriptComponent2d::PhScriptComponent2d() : _impl(std::make_unique<Impl>()) {}

PhScriptComponent2d::~PhScriptComponent2d() = default;

const std::string &PhScriptComponent2d::language() const {
  return _impl->language;
}

void PhScriptComponent2d::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

const std::string &PhScriptComponent2d::script() const { return _impl->script; }

void PhScriptComponent2d::setScript(const std::string &script) {
  if (_impl->script == script)
    return;
  _impl->script = script;
  notifyPropertyChanged("script");
}

PhSharedRef<PhScriptResource> PhScriptComponent2d::scriptResource() const {
  return _impl->scriptResource.shared();
}

void PhScriptComponent2d::setScriptResource(
    PhSharedRef<PhScriptResource> resource) {
  if (_impl->scriptResource.shared() == resource.shared())
    return;
  _impl->scriptResource.set(resource.shared());
  notifyPropertyChanged("scriptResource");
}

bool PhScriptComponent2d::runOnStart() const { return _impl->runOnStart; }

void PhScriptComponent2d::setRunOnStart(bool run) {
  if (_impl->runOnStart == run)
    return;
  _impl->runOnStart = run;
  notifyPropertyChanged("runOnStart");
}

bool PhScriptComponent2d::runOnUpdate() const { return _impl->runOnUpdate; }

void PhScriptComponent2d::setRunOnUpdate(bool run) {
  if (_impl->runOnUpdate == run)
    return;
  _impl->runOnUpdate = run;
  notifyPropertyChanged("runOnUpdate");
}

bool PhScriptComponent2d::lastSuccess() const {
  return _impl->lastResult.success;
}

const PhVariant &PhScriptComponent2d::lastValue() const {
  return _impl->lastResult.value;
}

const std::string &PhScriptComponent2d::lastOutput() const {
  return _impl->lastResult.output;
}

const std::string &PhScriptComponent2d::lastError() const {
  return _impl->lastResult.error;
}

const std::string &PhScriptComponent2d::lastDiagnostic() const {
  return _impl->lastResult.diagnostic;
}

bool PhScriptComponent2d::executeWithDelta(double deltaTime) {
  std::string code = _impl->script;
  std::string lang = _impl->language;
  PhScriptContext context;
  context.setValue("self", this);
  context.setValue("node", getNode());
  context.setValue("componentId", getId());
  context.setValue("componentName", getName());
  context.setValue("componentType", "PhScriptComponent2d");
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

bool PhScriptComponent2d::execute() { return executeWithDelta(0.0); }

void PhScriptComponent2d::onLoad() { _impl->scriptResource.setActive(true); }

void PhScriptComponent2d::onUnload() { _impl->scriptResource.setActive(false); }

void PhScriptComponent2d::onStart() {
  if (_impl->runOnStart)
    execute();
}

void PhScriptComponent2d::onUpdate(double deltaTime) {
  if (_impl->runOnUpdate)
    executeWithDelta(deltaTime);
}

PH_REGISTRATION {
  PhType<PhScriptComponent2d>("PhScriptComponent2d")
      .module("Phantom.Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "2D")
      .property(
          "language", [](const PhScriptComponent2d &c) { return c.language(); },
          [](PhScriptComponent2d &c, const std::string &v) {
            c.setLanguage(v);
          })
      .property(
          "script", [](const PhScriptComponent2d &c) { return c.script(); },
          [](PhScriptComponent2d &c, const std::string &v) { c.setScript(v); })
      .property("scriptResource", &PhScriptComponent2d::scriptResource,
                &PhScriptComponent2d::setScriptResource)
      .property("runOnStart", &PhScriptComponent2d::runOnStart,
                &PhScriptComponent2d::setRunOnStart)
      .property("runOnUpdate", &PhScriptComponent2d::runOnUpdate,
                &PhScriptComponent2d::setRunOnUpdate)
      .readonly_property("lastSuccess", &PhScriptComponent2d::lastSuccess)
      .readonly_property("lastValue", &PhScriptComponent2d::lastValue)
      .readonly_property("lastOutput", &PhScriptComponent2d::lastOutput)
      .readonly_property("lastError", &PhScriptComponent2d::lastError)
      .readonly_property("lastDiagnostic", &PhScriptComponent2d::lastDiagnostic)
      .method("execute", &PhScriptComponent2d::execute);
}
