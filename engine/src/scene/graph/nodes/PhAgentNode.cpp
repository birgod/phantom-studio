#include "PhAgentNode.hpp"
#include "PhAgentSession.hpp"
#include "PhAiServer.hpp"
#include "PhCliAgent.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhMcpServer.hpp"
#include "PhReflection.hpp"
#include <cstdint>

namespace {
constexpr const char *kDefaultSystemPrompt =
    "You are an autonomous agent running inside a Phantom Studio node graph. "
    "Use the provided tools to inspect and edit the scenes to fulfill the "
    "request. Discover scenes with scene_list and objects with scene_objects "
    "before editing by id. Finish with a one-line summary.";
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

  // Persistent backends (one is used per the provider): keep context across
  // triggers. PhAgentSession = in-engine API loop; PhCliAgent = CLI providers.
  std::unique_ptr<PhAgentSession> session;
  std::unique_ptr<PhCliAgent> cli;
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
  _impl->cli.reset();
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

  auto &engine = PhEngine::getInstance();
  auto *server = engine.getSubsystem<PhAiServer>();
  auto *mcp = engine.getSubsystem<PhMcpServer>();
  if (!server || !mcp) {
    _impl->resultError = "AI subsystem unavailable";
    return;
  }

  auto collect = [&](const PhAgentEvent &event) {
    if (event.type == PhAgentEvent::Type::AssistantText)
      _impl->resultText = event.text;
    else if (event.type == PhAgentEvent::Type::Error)
      _impl->resultError = event.text;
  };

  PhAiProvider *provider = _impl->jobProvider.empty()
                               ? server->getDefaultProvider()
                               : server->getProvider(_impl->jobProvider);
  if (!provider) {
    _impl->resultError = "provider not found: " + _impl->jobProvider;
    return;
  }

  if (provider->kind() == PhAiProvider::Kind::CliAgent) {
    if (mcp->httpPort() == 0)
      mcp->serveHttp(0); // ensure the subprocess has an MCP endpoint
    if (!_impl->cli)
      _impl->cli = std::make_unique<PhCliAgent>();
    _impl->cli->setConfig(provider->cliConfig());
    _impl->cli->setMcpUrl(
        "http://127.0.0.1:" + std::to_string(mcp->httpPort()) + "/mcp");
    _impl->cli->setModel(_impl->jobModel);
    _impl->cli->runTurn(_impl->jobPrompt, collect);
    return;
  }

  if (!_impl->session)
    _impl->session = std::make_unique<PhAgentSession>(*server, mcp->catalog());
  _impl->session->setProvider(_impl->jobProvider);
  _impl->session->setModel(_impl->jobModel);
  _impl->session->setSystemPrompt(_impl->jobSystem);
  _impl->session->setMaxIterations(_impl->jobMaxIterations);
  _impl->session->runTurn(_impl->jobPrompt, collect);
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
  PhType<PhAgentNode>("PhAgentNode")
      .module("Phantom.Graph")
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
