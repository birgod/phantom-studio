#include "ai/PhCliAgent.hpp"

#include "PhEngine.hpp"
#include "ai/PhChatModel.hpp"
#include "ai/PhToolCatalog.hpp"
#include "math/PhRandom.hpp"
#include "os/PhProcess.hpp"

#include <algorithm>
#include <filesystem>

using Json = PhArchive;

struct PhCliAgent::TurnEvents::State {
  std::mutex mutex;
  EventCallback callback;
};

PhCliAgent::TurnEvents::TurnEvents(EventCallback callback)
    : _state(std::make_shared<State>()) {
  _state->callback = std::move(callback);
}

PhCliAgent::TurnEvents::~TurnEvents() {
  std::lock_guard lock(_state->mutex);
  _state->callback = {};
}

PhAgentBackend::EventCallback PhCliAgent::TurnEvents::emitter() const {
  return [state = _state](const PhAgentEvent &event) {
    std::lock_guard lock(state->mutex);
    if (state->callback)
      state->callback(event);
  };
}

PhCliAgent::PhCliAgent(std::string program) : _program(std::move(program)) {}

PhCliAgent::~PhCliAgent() { stopProcess(); }

void PhCliAgent::setChatModel(std::shared_ptr<PhChatModel> model) {
  _model = model ? model->model() : std::string();
}

void PhCliAgent::cancel() {
  _cancelled.store(true);
  std::lock_guard lock(_procMutex);
  if (_toolCallsOpen)
    _toolCallsOpen->store(false);
  if (_proc)
    _proc->terminate();
}

PhAiResponse
PhCliAgent::completeTurn(const PhAgentTurn &turn,
                         const PhAiProvider::TokenCallback &onToken) {
  PhAiResponse out;
  std::string error;
  runTurn(turn, [&](const PhAgentEvent &event) {
    switch (event.type) {
    case PhAgentEvent::Type::AssistantText:
    case PhAgentEvent::Type::AssistantDelta:
      out.message.content += event.text;
      if (onToken)
        onToken(event.text);
      break;
    case PhAgentEvent::Type::Usage:
      out.promptTokens = event.contextTokens;
      out.completionTokens = event.outputTokens;
      break;
    case PhAgentEvent::Type::Error:
      error = event.text;
      break;
    default:
      break;
    }
  });
  if (!error.empty()) {
    out.errorMessage = error;
    out.message.content.clear();
    return out;
  }
  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  return out;
}

PhAiResponse PhCliAgent::complete(const PhAiRequest &request,
                                  const PhAiProvider::TokenCallback &onToken) {
  PhAiResponse stopped;
  stopped.errorMessage = "Cancelled";
  if (request.stop.stop_requested())
    return stopped;

  std::string instructions;
  std::vector<const PhAiMessage *> said;
  for (const auto &message : request.messages) {
    if (message.role != PhAiRole::System) {
      said.push_back(&message);
      continue;
    }
    if (!instructions.empty())
      instructions += "\n";
    instructions += message.content;
  }

  PhAgentTurn turn;
  for (const auto *message : said) {
    if (!turn.message.empty())
      turn.message += "\n\n";
    // Who said it matters only once somebody answered.
    if (said.size() > 1)
      turn.message += std::string(phAiRoleName(message->role)) + ": ";
    turn.message += message->content;
    for (const auto &image : message->images) {
      PhAgentAttachment picture;
      picture.kind = PhAgentAttachment::Kind::Image;
      picture.name = "image" + std::to_string(turn.attachments.size() + 1);
      picture.mimeType = image.mimeType;
      picture.base64 = image.base64;
      turn.attachments.push_back(std::move(picture));
    }
    for (const auto &document : message->documents) {
      PhAgentAttachment file;
      file.kind = PhAgentAttachment::Kind::Document;
      file.name = document.name;
      file.mimeType = document.mimeType;
      file.base64 = document.base64;
      turn.attachments.push_back(std::move(file));
    }
  }

  setModel(request.model);
  setSystemPrompt(instructions);
  _completion = true;
  PhAiResponse out;
  {
    const std::stop_callback stop(request.stop, [this] { cancel(); });
    out = completeTurn(turn, onToken);
  }
  _completion = false;
  return request.stop.stop_requested() ? stopped : out;
}

PhMcpServer *PhCliAgent::mcpServer() const {
  return _mcpServer ? _mcpServer
                    : PhEngine::instance().findSubsystem<PhMcpServer>();
}

bool PhCliAgent::prepareMcp() {
  auto *server = mcpServer();
  return !server || server->httpPort() != 0 || server->serveHttp(0);
}

std::string PhCliAgent::mcpUrl() const {
  auto *server = mcpServer();
  if (!server || server->httpPort() == 0)
    return {};
  return "http://127.0.0.1:" + std::to_string(server->httpPort()) + "/mcp";
}

bool PhCliAgent::isReadOnlyCall(const std::string &name,
                                const Json &args) const {
  for (const auto &tool : _tools.own)
    if (tool.name == name)
      return tool.readOnly || (tool.readOnlyWhen && tool.readOnlyWhen(args));
  auto *server = mcpServer();
  return _tools.catalog && server && server->catalog().isReadOnly(name, args);
}

std::vector<std::string> PhCliAgent::readOnlyToolNames() const {
  std::vector<std::string> names;
  for (const auto &tool : _tools.own)
    if (tool.readOnly)
      names.push_back(tool.name);
  if (auto *server = mcpServer(); server && _tools.catalog)
    for (const auto &name : server->catalog().names())
      if (server->catalog().isReadOnly(name) &&
          std::find(names.begin(), names.end(), name) == names.end())
        names.push_back(name);
  return names;
}

const std::string &
PhCliAgent::registerMcpAgent(std::vector<PhMcpServer::AgentTool> protocolTools,
                             PhMcpServer::ToolCallHandler toolCall) {
  if (_mcpAgent.empty())
    _mcpAgent = PhRandom::randId();
  auto *server = mcpServer();
  if (!server)
    return _mcpAgent;
  PhMcpServer::AgentHooks hooks;
  hooks.tools = std::move(protocolTools);
  for (const auto &own : _tools.own) {
    PhMcpServer::AgentTool tool;
    tool.spec = Json::object(
        {{"name", own.name},
         {"description", own.description},
         {"inputSchema",
          own.inputSchema.isNull() ? Json::object() : own.inputSchema}});
    tool.call = [handler = own.handler](const Json &args) {
      try {
        return PhMcpServer::toolResult(handler(args));
      } catch (const std::exception &error) {
        return PhMcpServer::toolError(error.what());
      }
    };
    hooks.tools.push_back(std::move(tool));
  }
  hooks.toolCall = std::move(toolCall);
  hooks.catalog = _tools.catalog;
  server->registerAgent(_mcpAgent, std::move(hooks));
  return _mcpAgent;
}

Json PhCliAgent::mcpHeaders() const {
  Json headers = Json::object();
  if (auto *server = mcpServer(); server && !server->authToken().empty())
    headers["Authorization"] = "Bearer " + server->authToken();
  if (!_mcpAgent.empty())
    headers[PhMcpServer::kAgentHeader] = _mcpAgent;
  return headers;
}

PhMcpServer::ToolCallHandler
PhCliAgent::approvingToolCalls(EventCallback emit) {
  auto open = std::make_shared<std::atomic<bool>>(true);
  {
    std::lock_guard lock(_procMutex);
    _toolCallsOpen = open;
    if (_cancelled.load())
      open->store(false);
  }
  // The handler must not reach back into this agent: a call can still be
  // waiting on a person when the agent is destroyed. So what reads is decided
  // now, against the tools this turn has.
  std::vector<std::string> reads;
  for (const auto &tool : _tools.own)
    if (tool.readOnly)
      reads.push_back(tool.name);
  return [approval = _approval, &catalog = mcpServer()->catalog(),
          reads = std::move(reads), emit = std::move(emit),
          open](const std::string &name, const Json &input,
                const std::function<Json()> &execute) {
    PhAgentEvent event;
    event.type = PhAgentEvent::Type::ToolCall;
    event.toolId = PhRandom::randId();
    event.toolName = name;
    event.toolArgs = input;
    emit(event);
    const bool allowed =
        open->load() &&
        (!approval ||
         std::find(reads.begin(), reads.end(), name) != reads.end() ||
         catalog.isReadOnly(name, input) ||
         approval({event.toolId, name, input}));
    const Json result =
        allowed && open->load()
            ? execute()
            : Json::object(
                  {{"content",
                    Json::array({Json::object(
                        {{"type", "text"},
                         {"text", "Tool rejected or cancelled by user"}})})},
                   {"isError", true}});
    event.type = PhAgentEvent::Type::ToolResult;
    event.toolResult = result;
    event.toolError = result.value("isError", false);
    emit(event);
    return result;
  };
}

std::string PhCliAgent::launchDirectory() const {
  if (!_replacesBuiltInAgent)
    return _workingDirectory;
  // A CLI reads instructions (CLAUDE.md, AGENTS.md) from where it runs and
  // the folders above; a character must not start out as the developer's
  // assistant. One fixed place, so a conversation resumes where it was left.
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path directory = fs::temp_directory_path(ec) / "phantom-agent";
  fs::create_directories(directory, ec);
  return directory.string();
}

bool PhCliAgent::startProcess(
    const std::vector<std::string> &args,
    const std::vector<std::pair<std::string, std::string>> &envSet,
    const std::vector<std::string> &envUnset) {
  auto proc = std::make_shared<PhProcess>();
  if (!proc->start(_program, args, envSet, envUnset, launchDirectory()))
    return false;
  std::lock_guard lock(_procMutex);
  _proc = std::move(proc);
  if (_cancelled.load()) // cancel() ran before there was a process to stop
    _proc->terminate();
  return true;
}

std::shared_ptr<PhProcess> PhCliAgent::process() const {
  std::lock_guard lock(_procMutex);
  return _proc;
}

bool PhCliAgent::processRunning() const {
  std::lock_guard lock(_procMutex);
  return _proc && _proc->isRunning();
}

void PhCliAgent::stopProcess() {
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = std::move(_proc);
    if (_toolCallsOpen)
      _toolCallsOpen->store(false);
  }
  if (proc && proc->isRunning())
    proc->terminate();
  if (!_mcpAgent.empty()) {
    if (auto *server = mcpServer())
      server->unregisterAgent(_mcpAgent);
    _mcpAgent.clear();
  }
}

void PhCliAgent::appendDiagnosticLine(std::string &diagnostics,
                                      const std::string &line) {
  if (line.empty() || diagnostics.size() > 4096)
    return;
  if (!diagnostics.empty())
    diagnostics.push_back('\n');
  diagnostics += line.substr(0, 1024);
}
