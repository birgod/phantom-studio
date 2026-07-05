#include "PhScriptNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhScriptResource.hpp"
#include "PhScriptTypes.hpp"
#include "PhScriptingServer.hpp"
#include <cctype>
#include <utility>
#include <vector>

namespace {

std::string scriptIdentifierForPort(const std::string &name) {
  std::string result = "input_";
  bool previousUnderscore = false;
  for (unsigned char ch : name) {
    if (std::isalnum(ch)) {
      result.push_back(static_cast<char>(std::tolower(ch)));
      previousUnderscore = false;
      continue;
    }
    if (!previousUnderscore) {
      result.push_back('_');
      previousUnderscore = true;
    }
  }
  while (!result.empty() && result.back() == '_')
    result.pop_back();
  return result == "input" ? "input_value" : result;
}

} // namespace

struct PhScriptNode::Impl {
  std::string language = "python";
  std::string script;
  PhResourceRef<PhScriptResource> scriptResource;

  std::string jobLanguage;
  std::string jobScript;
  PhScriptContext jobContext;

  PhScriptResult result;

  bool running = false;
  bool success = false;
  PhVariant value;
  std::string output;
  std::string error;
  std::string diagnostic;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhScriptNode::PhScriptNode() : _impl(std::make_unique<Impl>()) {
  setName("Script");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("code", "string");
  addInput("language", "string");
  addOutput("running", "bool");
  addOutput("success", "bool");
  addOutput("value", "any");
  addOutput("output", "string");
  addOutput("error", "string");
  addOutput("diagnostic", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhScriptNode::~PhScriptNode() = default;

const std::string &PhScriptNode::language() const { return _impl->language; }
void PhScriptNode::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

const std::string &PhScriptNode::script() const { return _impl->script; }
void PhScriptNode::setScript(const std::string &script) {
  if (_impl->script == script)
    return;
  _impl->script = script;
  notifyPropertyChanged("script");
}

PhSharedRef<PhScriptResource> PhScriptNode::scriptResource() const {
  return _impl->scriptResource.shared();
}

void PhScriptNode::setScriptResource(PhSharedRef<PhScriptResource> resource) {
  if (_impl->scriptResource.shared() == resource.shared())
    return;
  _impl->scriptResource.set(resource.shared());
  notifyPropertyChanged("scriptResource");
}

void PhScriptNode::onAsyncReset() {
  _impl->running = false;
  _impl->success = false;
  _impl->value = PhVariant();
  _impl->output.clear();
  _impl->error.clear();
  _impl->diagnostic.clear();
  _impl->result = {};
}

bool PhScriptNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobScript = _impl->script;
  _impl->jobLanguage = _impl->language;
  _impl->jobContext = {};
  _impl->jobContext.setValue("self", this);
  _impl->jobContext.setValue("node", this);
  _impl->jobContext.setValue("nodeId", getId());
  _impl->jobContext.setValue("nodeName", getName());
  _impl->jobContext.setValue("trigger", triggerValue);

  std::vector<std::string> inputNames;
  std::vector<PhVariant> inputValues;
  std::vector<PhVariant> inputRevisions;
  inputNames.reserve(ins.size());
  inputValues.reserve(ins.size());
  inputRevisions.reserve(ins.size());
  for (auto *input : ins) {
    if (!input)
      continue;
    inputNames.push_back(input->getName());
    inputValues.push_back(input->value());
    inputRevisions.emplace_back(static_cast<int64_t>(input->revision()));
    _impl->jobContext.setValue(scriptIdentifierForPort(input->getName()),
                               input->value());
  }
  _impl->jobContext.setValue(
      "inputNames",
      std::make_shared<std::vector<std::string>>(std::move(inputNames)));
  _impl->jobContext.setValue(
      "inputValues",
      std::make_shared<std::vector<PhVariant>>(std::move(inputValues)));
  _impl->jobContext.setValue(
      "inputRevisions",
      std::make_shared<std::vector<PhVariant>>(std::move(inputRevisions)));
  _impl->jobContext.setValue("inputCount", static_cast<int64_t>(ins.size()));

  if (auto *resource = _impl->scriptResource.get()) {
    if (!resource->isLoaded())
      resource->load();
    if (!resource->code().empty()) {
      _impl->jobScript = resource->code();
      _impl->jobLanguage = resource->language();
      _impl->jobContext.setValue("resourceId", resource->getId());
    }
  }

  if (ins.size() > 1 && ins[1]->value().isValid() &&
      !ins[1]->value().isNull()) {
    const std::string inputScript = ins[1]->value().toString();
    _impl->jobContext.setValue("codeInput", ins[1]->value());
    if (!inputScript.empty())
      _impl->jobScript = inputScript;
  }

  if (ins.size() > 2 && ins[2]->value().isValid() &&
      !ins[2]->value().isNull()) {
    const std::string inputLanguage = ins[2]->value().toString();
    _impl->jobContext.setValue("languageInput", ins[2]->value());
    if (!inputLanguage.empty())
      _impl->jobLanguage = inputLanguage;
  }
  _impl->jobContext.setValue("language", _impl->jobLanguage);

  _impl->running = true;
  _impl->success = false;
  _impl->value = PhVariant();
  _impl->output.clear();
  _impl->error.clear();
  _impl->diagnostic.clear();
  _impl->result = {};
  return true;
}

void PhScriptNode::onLoad() { _impl->scriptResource.setActive(true); }

void PhScriptNode::onUnload() { _impl->scriptResource.setActive(false); }

void PhScriptNode::runJob() {
  if (_impl->jobLanguage.empty()) {
    _impl->result = PhScriptResult::fail("No scripting language set");
    return;
  }
  if (_impl->jobScript.empty()) {
    _impl->result = PhScriptResult::fail("No script set");
    return;
  }

  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!server) {
    _impl->result = PhScriptResult::fail("PhScriptingServer is not available");
    return;
  }

  _impl->result = server->runStringWithContext(
      _impl->jobScript, _impl->jobLanguage, _impl->jobContext);
}

void PhScriptNode::publishResult() {
  _impl->running = false;
  _impl->success = _impl->result.success;
  _impl->value = std::move(_impl->result.value);
  _impl->output = std::move(_impl->result.output);
  _impl->error = std::move(_impl->result.error);
  _impl->diagnostic = std::move(_impl->result.diagnostic);
  ++_impl->donePulse;
  if (!_impl->success)
    ++_impl->failedPulse;
}

void PhScriptNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(_impl->running);
  if (outs.size() > 1)
    outs[1]->setValue(_impl->success);
  if (outs.size() > 2)
    outs[2]->setValue(_impl->value);
  if (outs.size() > 3)
    outs[3]->setValue(_impl->output);
  if (outs.size() > 4)
    outs[4]->setValue(_impl->error);
  if (outs.size() > 5)
    outs[5]->setValue(_impl->diagnostic);
  if (outs.size() > 6 && _impl->donePulse > 0)
    outs[6]->setValue(_impl->donePulse);
  if (outs.size() > 7 && _impl->failedPulse > 0)
    outs[7]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhScriptNode>("PhScriptNode")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta("category", "Scripting")
      .property(
          "language", [](const PhScriptNode &n) { return n.language(); },
          [](PhScriptNode &n, const std::string &v) { n.setLanguage(v); })
      .property(
          "script", [](const PhScriptNode &n) { return n.script(); },
          [](PhScriptNode &n, const std::string &v) { n.setScript(v); })
      .property("scriptResource", &PhScriptNode::scriptResource,
                &PhScriptNode::setScriptResource);
}
