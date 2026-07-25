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

bool PhScriptNode::lastSuccess() const { return _impl->success; }

const PhScriptResult &PhScriptNode::lastResult() const { return _impl->result; }

const PhVariant &PhScriptNode::lastValue() const { return _impl->value; }

const std::string &PhScriptNode::lastOutput() const { return _impl->output; }

const std::string &PhScriptNode::lastError() const { return _impl->error; }

const std::string &PhScriptNode::lastDiagnostic() const {
  return _impl->diagnostic;
}

void PhScriptNode::notifyResultProperties() {
  notifyPropertyChanged("lastSuccess");
  notifyPropertyChanged("lastResult");
  notifyPropertyChanged("lastValue");
  notifyPropertyChanged("lastOutput");
  notifyPropertyChanged("lastError");
  notifyPropertyChanged("lastDiagnostic");
}

void PhScriptNode::onAsyncReset() {
  _impl->running = false;
  _impl->success = false;
  _impl->value = PhVariant();
  _impl->output.clear();
  _impl->error.clear();
  _impl->diagnostic.clear();
  _impl->result = {};
  notifyResultProperties();
}

namespace {

void mergeScriptContext(PhScriptContext &target,
                        const PhScriptContext &source) {
  for (const auto &entry : source.values)
    target.setValue(entry.name, entry.value);
}

PhScriptContext buildScriptNodeContext(PhScriptNode &node,
                                       const PhVariant &triggerValue) {
  PhScriptContext context;
  context.setValue("self", &node);
  context.setValue("node", &node);
  context.setValue("nodeId", node.getId());
  context.setValue("nodeName", node.getName());
  context.setValue("trigger", triggerValue);

  const auto ins = node.getInputs();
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
    context.setValue(scriptIdentifierForPort(input->getName()), input->value());
  }
  context.setValue("inputNames", std::make_shared<std::vector<std::string>>(
                                     std::move(inputNames)));
  context.setValue("inputValues", std::make_shared<std::vector<PhVariant>>(
                                      std::move(inputValues)));
  context.setValue("inputRevisions", std::make_shared<std::vector<PhVariant>>(
                                         std::move(inputRevisions)));
  context.setValue("inputCount", static_cast<int64_t>(ins.size()));
  return context;
}

void applyScriptNodeSources(PhResourceRef<PhScriptResource> &scriptResource,
                            PhScriptNode &node, std::string &script,
                            std::string &language, PhScriptContext &context,
                            bool allowInputOverrides) {
  if (auto *resource = scriptResource.get()) {
    if (!resource->isLoaded())
      resource->load();
    if (!resource->code().empty()) {
      script = resource->code();
      language = resource->language();
      context.setValue("resourceId", resource->getId());
    }
  }

  if (!allowInputOverrides)
    return;

  const auto ins = node.getInputs();
  if (ins.size() > 1 && ins[1]->value().isValid() &&
      !ins[1]->value().isNull()) {
    const std::string inputScript = ins[1]->value().toString();
    context.setValue("codeInput", ins[1]->value());
    if (!inputScript.empty())
      script = inputScript;
  }

  if (ins.size() > 2 && ins[2]->value().isValid() &&
      !ins[2]->value().isNull()) {
    const std::string inputLanguage = ins[2]->value().toString();
    context.setValue("languageInput", ins[2]->value());
    if (!inputLanguage.empty())
      language = inputLanguage;
  }
}

PhScriptResult runScriptNodeCode(const std::string &script,
                                 const std::string &language,
                                 const PhScriptContext &context) {
  if (language.empty())
    return PhScriptResult::fail("No scripting language set");
  if (script.empty())
    return PhScriptResult::fail("No script set");

  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!server)
    return PhScriptResult::fail("PhScriptingServer is not available");

  return server->runStringWithContext(script, language, context);
}

} // namespace

void PhScriptNode::publishResult() {
  _impl->running = false;
  _impl->success = _impl->result.success;
  _impl->value = _impl->result.value;
  _impl->output = _impl->result.output;
  _impl->error = _impl->result.error;
  _impl->diagnostic = _impl->result.diagnostic;
  ++_impl->donePulse;
  if (!_impl->success)
    ++_impl->failedPulse;
  notifyResultProperties();
}

PhScriptResult PhScriptNode::run() { return runWithContext({}); }

PhScriptResult PhScriptNode::runWithContext(const PhScriptContext &context) {
  const auto ins = getInputs();
  const PhVariant triggerValue =
      ins.empty() ? PhVariant() : ins.front()->value();
  std::string script = _impl->script;
  std::string language = _impl->language;
  PhScriptContext executionContext =
      buildScriptNodeContext(*this, triggerValue);
  applyScriptNodeSources(_impl->scriptResource, *this, script, language,
                         executionContext, true);
  mergeScriptContext(executionContext, context);
  executionContext.setValue("language", language);

  _impl->running = false;
  _impl->result = runScriptNodeCode(script, language, executionContext);
  publishResult();
  onProcessTick();
  return _impl->result;
}

PhScriptResult PhScriptNode::runString(const std::string &script,
                                       const std::string &language) {
  return runStringWithContext(script, language, {});
}

PhScriptResult
PhScriptNode::runStringWithContext(const std::string &script,
                                   const std::string &language,
                                   const PhScriptContext &context) {
  const auto ins = getInputs();
  const PhVariant triggerValue =
      ins.empty() ? PhVariant() : ins.front()->value();
  const std::string executionLanguage =
      language.empty() ? _impl->language : language;
  PhScriptContext executionContext =
      buildScriptNodeContext(*this, triggerValue);
  mergeScriptContext(executionContext, context);
  executionContext.setValue("language", executionLanguage);

  _impl->running = false;
  _impl->result =
      runScriptNodeCode(script, executionLanguage, executionContext);
  publishResult();
  onProcessTick();
  return _impl->result;
}

bool PhScriptNode::execute() { return run().success; }

bool PhScriptNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobScript = _impl->script;
  _impl->jobLanguage = _impl->language;
  _impl->jobContext = buildScriptNodeContext(*this, triggerValue);
  applyScriptNodeSources(_impl->scriptResource, *this, _impl->jobScript,
                         _impl->jobLanguage, _impl->jobContext, true);
  _impl->jobContext.setValue("language", _impl->jobLanguage);

  _impl->running = true;
  _impl->success = false;
  _impl->value = PhVariant();
  _impl->output.clear();
  _impl->error.clear();
  _impl->diagnostic.clear();
  _impl->result = {};
  notifyResultProperties();
  return true;
}

void PhScriptNode::onLoad() { _impl->scriptResource.setActive(true); }

void PhScriptNode::onUnload() { _impl->scriptResource.setActive(false); }

void PhScriptNode::runJob() {
  _impl->result = runScriptNodeCode(_impl->jobScript, _impl->jobLanguage,
                                    _impl->jobContext);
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
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "Scripting")
      .property(
          "language", [](const PhScriptNode &n) { return n.language(); },
          [](PhScriptNode &n, const std::string &v) { n.setLanguage(v); })
      .property(
          "script", [](const PhScriptNode &n) { return n.script(); },
          [](PhScriptNode &n, const std::string &v) { n.setScript(v); })
      .property("scriptResource", &PhScriptNode::scriptResource,
                &PhScriptNode::setScriptResource)
      .readonly_property("lastSuccess", &PhScriptNode::lastSuccess)
      .readonly_property("lastResult", &PhScriptNode::lastResult)
      .readonly_property("lastValue", &PhScriptNode::lastValue)
      .readonly_property("lastOutput", &PhScriptNode::lastOutput)
      .readonly_property("lastError", &PhScriptNode::lastError)
      .readonly_property("lastDiagnostic", &PhScriptNode::lastDiagnostic)
      .method("run", &PhScriptNode::run)
      .method("runWithContext", &PhScriptNode::runWithContext)
      .parameter_names({"context"})
      .method("runString", &PhScriptNode::runString)
      .parameter_names({"script", "language"})
      .defaults({std::string()})
      .method("runStringWithContext", &PhScriptNode::runStringWithContext)
      .parameter_names({"script", "language", "context"})
      .method("execute", &PhScriptNode::execute);
}
