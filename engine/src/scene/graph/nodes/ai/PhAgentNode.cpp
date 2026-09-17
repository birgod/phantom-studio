#include "PhAgentNode.hpp"
#include "PhAgentSession.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include <cstdint>

namespace {
constexpr const char *kDefaultSystemPrompt =
    "You are an autonomous agent running inside a Phantom Studio node graph. "
    "Use the provided tools to inspect and edit the scenes to fulfill the "
    "request. Find the open scenes with object_call { subsystem: "
    "\"SceneServer\", method: \"getSceneInfos\" } and their objects with "
    "getObjectDirectory before editing by id. Finish with a one-line "
    "summary.";
}

struct PhAgentNode::Impl {
  // Authoring properties (graph thread).
  std::string provider;
  std::string model;
  std::string systemPrompt = kDefaultSystemPrompt;
  int maxIterations = 8;

  // Snapshot for the worker.
  std::string jobPrompt;
  std::string jobProvider;
  std::string jobModel;
  std::string jobSystem;
  int jobMaxIterations = 8;

  // Result from the worker.
  std::string resultText;
  std::string resultError;

  // Published outputs.
  std::string response;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  // Keeps context across triggers.
  std::unique_ptr<PhAgentSession> session;
};

PhAgentNode::PhAgentNode() : _impl(std::make_unique<Impl>()) {
  setName("Agent");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("prompt", "string");
  addOutput("response", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhAgentNode::~PhAgentNode() = default;

const std::string &PhAgentNode::provider() const { return _impl->provider; }
void PhAgentNode::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  notifyPropertyChanged("provider");
}

const std::string &PhAgentNode::model() const { return _impl->model; }
void PhAgentNode::setModel(const std::string &model) {
  if (_impl->model == model)
    return;
  _impl->model = model;
  notifyPropertyChanged("model");
}

const std::string &PhAgentNode::systemPrompt() const {
  return _impl->systemPrompt;
}
void PhAgentNode::setSystemPrompt(const std::string &prompt) {
  if (_impl->systemPrompt == prompt)
    return;
  _impl->systemPrompt = prompt;
  notifyPropertyChanged("systemPrompt");
}

int PhAgentNode::maxIterations() const { return _impl->maxIterations; }
void PhAgentNode::setMaxIterations(int maxIterations) {
  if (_impl->maxIterations == maxIterations)
    return;
  _impl->maxIterations = maxIterations;
  notifyPropertyChanged("maxIterations");
}

void PhAgentNode::onAsyncReset() {
  _impl->response.clear();
  _impl->error.clear();
  _impl->session.reset(); // new run starts a fresh conversation
}

bool PhAgentNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  const PhVariant promptValue = ins.size() > 1 ? ins[1]->value() : PhVariant();
  _impl->jobPrompt = promptValue.toString();
  _impl->jobProvider = _impl->provider;
  _impl->jobModel = _impl->model;
  _impl->jobSystem = _impl->systemPrompt;
  _impl->jobMaxIterations = _impl->maxIterations;
  return true;
}

void PhAgentNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  if (!_impl->session)
    _impl->session = std::make_unique<PhAgentSession>();
  auto &session = *_impl->session;
  session.setProvider(_impl->jobProvider);
  session.setModel(_impl->jobModel);
  session.setSystemPrompt(_impl->jobSystem);
  session.setMaxIterations(_impl->jobMaxIterations);
  session.send(_impl->jobPrompt, nullptr,
               [&](size_t, const PhAgentEntry &entry) {
                 if (entry.kind == PhAgentEntry::Kind::Assistant)
                   _impl->resultText = entry.text;
                 else if (entry.kind == PhAgentEntry::Kind::Error)
                   _impl->resultError = entry.text;
               });
}

void PhAgentNode::publishResult() {
  _impl->response = _impl->resultText;
  _impl->error = _impl->resultError;
  ++_impl->donePulse;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
}

void PhAgentNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->response));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->error));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhAgentNode>("AgentNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .property(
          "provider", [](const PhAgentNode &n) { return n.provider(); },
          [](PhAgentNode &n, const std::string &v) { n.setProvider(v); })
      .property(
          "model", [](const PhAgentNode &n) { return n.model(); },
          [](PhAgentNode &n, const std::string &v) { n.setModel(v); })
      .property(
          "systemPrompt", [](const PhAgentNode &n) { return n.systemPrompt(); },
          [](PhAgentNode &n, const std::string &v) { n.setSystemPrompt(v); })
      .property(
          "maxIterations",
          [](const PhAgentNode &n) { return n.maxIterations(); },
          [](PhAgentNode &n, int v) { n.setMaxIterations(v); });
}
