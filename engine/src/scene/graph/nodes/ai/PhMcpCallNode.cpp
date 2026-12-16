#include "scene/graph/nodes/ai/PhMcpCallNode.hpp"

#include "ai/PhMcpClient.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ai/PhMcpConnectionResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"

#include <cstdint>

struct PhMcpCallNode::Impl {
  PhRef<PhMcpConnectionResource> server;
  std::string tool;
  std::string arguments = "{}";

  // Taken in prepareJob() for the worker.
  std::shared_ptr<PhMcpConnectionResource> jobServer;
  std::string jobTool;
  PhArchive jobArguments;
  std::string jobError;

  // The worker's.
  PhArchive resultValue;
  std::string resultText;
  std::string resultError;

  // Published.
  PhVariant result;
  std::string text;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhMcpCallNode::PhMcpCallNode() : _impl(std::make_unique<Impl>()) {
  setName("MCP Call");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("arguments", "json");
  addOutput("result", "json");
  addOutput("text", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhMcpCallNode::~PhMcpCallNode() { onStop(); }

PhRef<PhMcpConnectionResource> PhMcpCallNode::server() const {
  return _impl->server.shared();
}
void PhMcpCallNode::setServer(PhRef<PhMcpConnectionResource> server) {
  if (_impl->server.shared() == server.shared())
    return;
  _impl->server = server.shared();
  notifyPropertyChanged("server");
}

const std::string &PhMcpCallNode::tool() const { return _impl->tool; }
void PhMcpCallNode::setTool(const std::string &tool) {
  if (_impl->tool == tool)
    return;
  _impl->tool = tool;
  notifyPropertyChanged("tool");
}

const std::string &PhMcpCallNode::arguments() const {
  return _impl->arguments;
}
void PhMcpCallNode::setArguments(const std::string &arguments) {
  if (_impl->arguments == arguments)
    return;
  _impl->arguments = arguments;
  syncHoles({_impl->arguments});
  notifyPropertyChanged("arguments");
}

std::string PhMcpCallNode::toolChoices() const {
  const auto server = _impl->server.shared();
  return server ? server->allowedToolChoices() : std::string();
}

PhDiagnostic PhMcpCallNode::status() const {
  const auto server = _impl->server.shared();
  if (!server)
    return PhDiagnostic::info("Choose an MCP Server asset.");
  if (_impl->tool.empty())
    return PhDiagnostic::info("Choose the tool to call.");
  if (!server->allows(_impl->tool))
    return PhDiagnostic::error(_impl->tool +
                               " is not one of the tools the asset allows.");
  return server->getStatus();
}

void PhMcpCallNode::onAsyncReset() {
  _impl->result = PhVariant();
  _impl->text.clear();
  _impl->error.clear();
}

bool PhMcpCallNode::prepareJob() {
  auto *trigger = findInput("trigger");
  if (!trigger || !detectTrigger(trigger->value()))
    return false;
  _impl->jobServer = _impl->server.shared();
  _impl->jobTool = _impl->tool;
  _impl->jobError.clear();
  _impl->jobArguments = PhArchive();
  if (const auto *port = findInput("arguments");
      port && phIsStructured(port->value())) {
    _impl->jobArguments = phValueToArchive(port->value());
  } else {
    const std::string text = filled(_impl->arguments, PhTextEncoding::Json);
    bool ok = text.find_first_not_of(" \t\r\n") == std::string::npos;
    _impl->jobArguments = ok ? PhArchive::object() : PhArchive::fromJson(text, &ok);
    if (!ok || !_impl->jobArguments.isObject())
      _impl->jobError = "the arguments are not a JSON object: " + text;
  }
  return true;
}

PhRequestOutcome PhMcpCallNode::runRequest() {
  _impl->resultValue = PhArchive();
  _impl->resultText.clear();
  _impl->resultError.clear();
  if (!_impl->jobError.empty()) {
    _impl->resultError = _impl->jobError;
    return PhRequestOutcome::Failed;
  }
  if (!_impl->jobServer) {
    _impl->resultError = "no server: choose an MCP Server asset";
    return PhRequestOutcome::Failed;
  }
  if (_impl->jobTool.empty()) {
    _impl->resultError = "no tool: choose the tool to call";
    return PhRequestOutcome::Failed;
  }
  if (!_impl->jobServer->allows(_impl->jobTool)) {
    _impl->resultError =
        _impl->jobTool + " is not one of the tools the asset allows";
    return PhRequestOutcome::Failed;
  }
  std::string error;
  auto client = _impl->jobServer->client(error);
  if (!client) {
    _impl->resultError = error;
    return PhRequestOutcome::TryAgain;
  }
  const PhArchive result =
      client->call(_impl->jobTool, _impl->jobArguments, error, stopToken());
  if (!error.empty()) {
    _impl->resultError = error;
    return PhRequestOutcome::TryAgain;
  }
  _impl->resultText = phMcpResultText(result);
  _impl->resultValue = phMcpResultValue(result);
  // The tool ran and said it failed: asking again does the same.
  if (result.value("isError", false)) {
    _impl->resultError = _impl->resultText.empty()
                             ? _impl->jobTool + " failed"
                             : _impl->resultText;
    return PhRequestOutcome::Failed;
  }
  return PhRequestOutcome::Done;
}

void PhMcpCallNode::publishResult() {
  _impl->jobServer.reset();
  _impl->result = _impl->resultValue.toVariant();
  _impl->text = _impl->resultText;
  _impl->error = _impl->resultError;
  if (_impl->error.empty())
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhMcpCallNode::onProcessTick() {
  if (auto *out = findOutput("result"))
    out->setValue(_impl->result);
  if (auto *out = findOutput("text"))
    out->setValue(PhVariant(_impl->text));
  if (auto *out = findOutput("error"))
    out->setValue(PhVariant(_impl->error));
  if (auto *out = findOutput("done"); out && _impl->donePulse > 0)
    out->setValue(_impl->donePulse);
  if (auto *out = findOutput("failed"); out && _impl->failedPulse > 0)
    out->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhMcpCallNode>("McpCallNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("MCP Call"))
      .type_meta(PhMeta::Description,
                 "Calls one tool of an MCP server (an MCP Server asset) when "
                 "triggered, with `arguments`; its answer is on `result`.")
      .property("server", &PhMcpCallNode::server, &PhMcpCallNode::setServer)
      .meta(PhMeta::Description, "The MCP Server asset to call.")
      .property("tool", &PhMcpCallNode::tool, &PhMcpCallNode::setTool)
      .meta("options_method", "toolChoices")
      .meta(PhMeta::Description, "The tool to call, by name.")
      .method("toolChoices", &PhMcpCallNode::toolChoices)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "The server's tools, as last listed.")
      .property("arguments", &PhMcpCallNode::arguments,
                &PhMcpCallNode::setArguments)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "What it is called with, a JSON object: {\"path\": {{file}}} -- a "
            "hole is a JSON value of its own outside quotes, the value's text "
            "inside them. An `arguments` input that carries an object stands "
            "in for it.")
      .readonly_property("status", &PhMcpCallNode::status)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Whether it can be called.");
}
