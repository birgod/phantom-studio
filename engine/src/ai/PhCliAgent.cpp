#include "PhCliAgent.hpp"
#include "PhEngine.hpp"
#include "PhMcpServer.hpp"
#include "PhProcess.hpp"
#include "PhRandom.hpp"
#include "PhToolCatalog.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;

struct TurnEvents {
  std::mutex mutex;
  PhAgentBackend::EventCallback callback;
  void emit(const PhAgentEvent &event) {
    std::lock_guard lock(mutex);
    if (callback)
      callback(event);
  }
};

// A pending HTTP approval may outlive the turn and its caller.
struct DisconnectEvents {
  std::shared_ptr<TurnEvents> events;
  ~DisconnectEvents() {
    std::lock_guard lock(events->mutex);
    events->callback = {};
  }
};

constexpr std::string_view kPhantomToolPrefix = "mcp__phantom__";

PhAgentEvent makeError(const std::string &text) {
  PhAgentEvent e;
  e.type = PhAgentEvent::Type::Error;
  e.text = text;
  return e;
}

// Tools reached through our own MCP server are named as the catalog names
// them, so both backends report the same tool the same way.
std::string toolName(const std::string &cliName) {
  return cliName.starts_with(kPhantomToolPrefix)
             ? cliName.substr(kPhantomToolPrefix.size())
             : cliName;
}

void appendDiagnosticLine(std::string &diagnostics, const std::string &line) {
  if (line.empty() || diagnostics.size() > 4096)
    return;
  if (!diagnostics.empty())
    diagnostics.push_back('\n');
  diagnostics += line.substr(0, 1024);
}
} // namespace

PhCliAgent::PhCliAgent() = default;

PhCliAgent::~PhCliAgent() {
  stopProcess();
  clearAntigravityContext();
  if (!_mcpConfigPath.empty()) {
    std::error_code ec;
    std::filesystem::remove(_mcpConfigPath, ec);
  }
}

void PhCliAgent::setConfig(const PhCliAgentConfig &config) {
  if (_config.program == config.program &&
      _config.protocol == config.protocol &&
      _config.authMode == config.authMode &&
      _config.useApiKey == config.useApiKey)
    return;
  _config = config;
  stopProcess();
  _toolNames.clear();
}

void PhCliAgent::setApprovalCallback(ApprovalCallback callback) {
  const bool had = static_cast<bool>(_approval);
  _approval = std::move(callback);
  if (had != static_cast<bool>(_approval))
    stopProcess(); // whether prompts are routed is fixed at launch
  else if (_approval && !_agentToken.empty() &&
           _config.protocol == PhCliAgentConfig::Protocol::ClaudeStreamJson)
    if (auto *server = mcpServer())
      registerApproval(*server);
}

void PhCliAgent::registerApproval(PhMcpServer &server) {
  if (_agentToken.empty())
    _agentToken = PhRandom::randId();
  // The handler must not reach back into this agent: a prompt can still be
  // waiting on a person when the agent is destroyed.
  // A call that only reads is let through here: the CLI's allow list goes by
  // tool name, and object_call both reads and edits.
  server.setApprovalHandler(
      _agentToken,
      [approval = _approval, &catalog = server.catalog()](
          const std::string &name, const Json &input, const std::string &id) {
        const std::string tool = toolName(name);
        return catalog.isReadOnly(tool, input) || approval({id, tool, input});
      });
}

void PhCliAgent::clearAntigravityContext() {
  if (_antigravityContextId.empty())
    return;
  std::error_code ec;
  const auto root = std::filesystem::temp_directory_path(ec);
  if (!ec)
    std::filesystem::remove_all(root / ("phantom-agy-" + _antigravityContextId),
                                ec);
  _antigravityContextId.clear();
}

void PhCliAgent::reset() {
  stopProcess();
  clearAntigravityContext();
  _toolNames.clear();
  _sessionId.clear();
  _antigravityOutputTokens = 0;
  _antigravityContextTokens = 0;
}

void PhCliAgent::cancel() {
  _cancelled.store(true);
  std::lock_guard lock(_procMutex);
  if (_toolCallsActive)
    _toolCallsActive->store(false);
  if (_proc)
    _proc->terminate();
}

Json PhCliAgent::saveState() const {
  if (_sessionId.empty())
    return nullptr;
  Json state = {{"sessionId", _sessionId}};
  if (_config.protocol == PhCliAgentConfig::Protocol::AntigravityStreamJson)
    state["outputTokens"] = _antigravityOutputTokens;
  if (!_antigravityContextId.empty())
    state["contextId"] = _antigravityContextId;
  return state;
}

void PhCliAgent::restoreState(const Json &state) {
  stopProcess();
  clearAntigravityContext();
  const auto context = state.is_object()
                           ? state.value("contextId", std::string())
                           : std::string();
  if (!context.empty() && context.size() <= 64 &&
      context.find_first_not_of("0123456789abcdefABCDEF-") == std::string::npos)
    _antigravityContextId = context;
  _sessionId = state.is_object() ? state.value("sessionId", std::string())
                                 : std::string();
  _antigravityOutputTokens =
      state.is_object() ? state.value("outputTokens", 0) : 0;
  _antigravityContextTokens = 0;
}

PhMcpServer *PhCliAgent::mcpServer() const {
  return _mcpServer ? _mcpServer
                    : PhEngine::getInstance().getSubsystem<PhMcpServer>();
}

bool PhCliAgent::startProcess(
    const std::vector<std::string> &args,
    const std::vector<std::string> &envUnset,
    const std::vector<std::pair<std::string, std::string>> &envSet) {
  auto proc = std::make_shared<PhProcess>();
  if (!proc->start(_config.program, args, envSet, envUnset, _workingDirectory))
    return false;
  std::lock_guard lock(_procMutex);
  _proc = std::move(proc);
  if (_cancelled.load()) // cancel() ran before there was a process to stop
    _proc->terminate();
  return true;
}

void PhCliAgent::stopProcess() {
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = std::move(_proc);
    if (_toolCallsActive)
      _toolCallsActive->store(false);
  }
  if (proc && proc->isRunning())
    proc->terminate();
  if (!_agentToken.empty()) {
    if (auto *server = mcpServer()) {
      server->setApprovalHandler(_agentToken, {});
      server->setToolCallHandler(_agentToken, {});
    }
    _agentToken.clear();
  }
}

void PhCliAgent::registerToolCalls(const EventCallback &emit) {
  auto &server = *mcpServer();
  _agentToken = PhRandom::randId();
  auto active = std::make_shared<std::atomic<bool>>(true);
  {
    std::lock_guard lock(_procMutex);
    _toolCallsActive = active;
    if (_cancelled.load())
      active->store(false);
  }
  // The MCP request owns the call id, approval, and result. JSONL's MCP
  // events are suppressed below so each call appears exactly once.
  server.setToolCallHandler(
      _agentToken, [approval = _approval, &catalog = server.catalog(), emit,
                    active](const std::string &name, const Json &input,
                            const std::function<Json()> &execute) {
        PhAgentEvent event;
        event.type = PhAgentEvent::Type::ToolCall;
        event.toolId = PhRandom::randId();
        event.toolName = name;
        event.toolArgs = input;
        emit(event);
        const bool allowed =
            active->load() && (!approval || catalog.isReadOnly(name, input) ||
                               approval({event.toolId, name, input}));
        const Json result =
            allowed && active->load()
                ? execute()
                : Json{{"content",
                        {{{"type", "text"},
                          {"text", "Tool rejected or cancelled by user"}}}},
                       {"isError", true}};
        event.type = PhAgentEvent::Type::ToolResult;
        event.toolResult = result;
        event.toolError = result.value("isError", false);
        emit(event);
        return result;
      });
}

bool PhCliAgent::prepareMcpServer() {
  auto *server = mcpServer();
  return !server || server->httpPort() != 0 || server->serveHttp(0);
}

bool PhCliAgent::ensureClaudeProcess() {
  {
    std::lock_guard lock(_procMutex);
    if (_proc && _proc->isRunning() && _launchedModel == _model &&
        _launchedSystemPrompt == _systemPrompt)
      return true;
  }
  // Model and prompt are fixed at launch; --resume carries the conversation
  // into a process that has the new ones.
  stopProcess();
  _launchedModel = _model;
  _launchedSystemPrompt = _systemPrompt;

  std::vector<std::string> args{"-p",          "--input-format",
                                "stream-json", "--output-format",
                                "stream-json", "--include-partial-messages",
                                "--verbose"};

  if (PhMcpServer *server = mcpServer()) {
    if (!prepareMcpServer())
      return false;
    if (server->httpPort() != 0) {
      Json headers = Json::object();
      if (!server->authToken().empty())
        headers["Authorization"] = "Bearer " + server->authToken();

      std::string allowedTools = "mcp__phantom";
      if (_approval) {
        registerApproval(*server);
        headers[PhMcpServer::kAgentHeader] = _agentToken;
        // Reads go straight through; everything else asks.
        allowedTools.clear();
        for (const auto &name : server->catalog().names()) {
          if (!server->catalog().isReadOnly(name))
            continue;
          if (!allowedTools.empty())
            allowedTools.push_back(',');
          allowedTools += std::string(kPhantomToolPrefix) + name;
        }
        args.push_back("--permission-prompt-tool");
        args.push_back(std::string(kPhantomToolPrefix) +
                       PhMcpServer::kApprovalToolName);
      }

      namespace fs = std::filesystem;
      _mcpConfigPath =
          (fs::temp_directory_path() /
           ("phantom-mcp-" + std::to_string(reinterpret_cast<uintptr_t>(this)) +
            ".json"))
              .string();
      const Json config = {
          {"mcpServers",
           {{"phantom",
             {{"type", "http"},
              {"url", "http://127.0.0.1:" + std::to_string(server->httpPort()) +
                          "/mcp"},
              {"headers", headers}}}}}};
      std::ofstream(_mcpConfigPath) << config.dump();

      args.insert(args.end(), {"--strict-mcp-config", "--mcp-config",
                               _mcpConfigPath, "--allowedTools", allowedTools});
    }
  }

  if (!_model.empty())
    args.insert(args.end(), {"--model", _model});
  if (!_systemPrompt.empty())
    args.insert(args.end(), {"--append-system-prompt", _systemPrompt});
  if (!_sessionId.empty())
    args.insert(args.end(), {"--resume", _sessionId});

  std::vector<std::string> envUnset;
  if (!_config.useApiKey)
    envUnset.push_back("ANTHROPIC_API_KEY");
  return startProcess(args, envUnset);
}

void PhCliAgent::runTurn(const PhAgentTurn &turn,
                         const EventCallback &callback) {
  _cancelled.store(false);
  // Only Claude Code takes pictures; the others get a prompt, so what can be
  // said in text is said there.
  const std::string userMessage =
      turn.message + phAgentAttachmentsAsText(turn.attachments);
  if (_config.program.empty())
    _config.program =
        _config.protocol == PhCliAgentConfig::Protocol::CodexExecJson ? "codex"
        : _config.protocol == PhCliAgentConfig::Protocol::AntigravityStreamJson
            ? "agy"
            : "claude";
  if (_config.protocol == PhCliAgentConfig::Protocol::CodexExecJson) {
    runCodexTurn(userMessage, callback);
    return;
  }
  if (_config.protocol == PhCliAgentConfig::Protocol::AntigravityStreamJson) {
    for (const auto &attachment : turn.attachments)
      if (attachment.kind == PhAgentAttachment::Kind::Image ||
          attachment.kind == PhAgentAttachment::Kind::Document) {
        if (callback)
          callback(makeError("Antigravity CLI stream input supports text only; "
                             "use Gemini API for images and PDFs"));
        return;
      }
    runAntigravityTurn(userMessage, callback);
    return;
  }
  runClaudeTurn(turn, callback);
}

void PhCliAgent::runClaudeTurn(const PhAgentTurn &turn,
                               const EventCallback &callback) {
  auto emit = [&](const PhAgentEvent &e) {
    if (callback)
      callback(e);
  };

  if (!ensureClaudeProcess()) {
    emit(makeError("failed to start CLI agent (is `" + _config.program +
                   "` installed?)"));
    return;
  }
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = _proc;
  }
  if (!proc)
    return; // cancelled while starting

  Json content = Json::array(
      {{{"type", "text"},
        {"text", turn.message + phAgentAttachmentsAsText(turn.attachments)}}});
  for (const auto &attachment : turn.attachments) {
    if (attachment.kind == PhAgentAttachment::Kind::Image)
      content.push_back({{"type", "image"},
                         {"source",
                          {{"type", "base64"},
                           {"media_type", attachment.mimeType},
                           {"data", attachment.base64}}}});
    else if (attachment.kind == PhAgentAttachment::Kind::Document)
      content.push_back({{"type", "document"},
                         {"title", attachment.name},
                         {"source",
                          {{"type", "base64"},
                           {"media_type", attachment.mimeType},
                           {"data", attachment.base64}}}});
  }
  const Json envelope = {
      {"type", "user"},
      {"message", {{"role", "user"}, {"content", std::move(content)}}}};
  if (!proc->writeLine(envelope.dump())) {
    if (!_cancelled.load())
      emit(makeError("failed to send message to CLI agent"));
    return;
  }

  // With partial messages the text arrives twice: as deltas, then inside the
  // finished message. Deltas win; the message only contributes tool uses.
  bool streamedText = false;
  int contextTokens = 0;
  std::string line;
  while (proc->readLine(line)) {
    if (line.empty())
      continue;
    const Json j = Json::parse(line, nullptr, false);
    if (j.is_discarded())
      continue;
    const std::string type = j.value("type", std::string());

    if (type == "system") {
      const std::string sessionId = j.value("session_id", std::string());
      if (!sessionId.empty())
        _sessionId = sessionId;
    } else if (type == "stream_event") {
      const Json event = j.value("event", Json::object());
      const std::string eventType = event.value("type", std::string());
      if (eventType == "message_start") {
        streamedText = false;
      } else if (eventType == "content_block_delta") {
        const Json delta = event.value("delta", Json::object());
        if (delta.value("type", std::string()) != "text_delta")
          continue;
        PhAgentEvent e;
        e.type = PhAgentEvent::Type::AssistantDelta;
        e.text = delta.value("text", std::string());
        if (!e.text.empty()) {
          streamedText = true;
          emit(e);
        }
      }
    } else if (type == "assistant") {
      const Json msg = j.value("message", Json::object());
      const Json usage = msg.value("usage", Json::object());
      if (!usage.empty())
        contextTokens = usage.value("input_tokens", 0) +
                        usage.value("cache_read_input_tokens", 0) +
                        usage.value("cache_creation_input_tokens", 0);
      for (const auto &b : msg.value("content", Json::array())) {
        const std::string bt = b.value("type", std::string());
        if (bt == "text" && !streamedText) {
          PhAgentEvent e;
          e.type = PhAgentEvent::Type::AssistantText;
          e.text = b.value("text", std::string());
          if (!e.text.empty())
            emit(e);
        } else if (bt == "tool_use") {
          PhAgentEvent e;
          e.type = PhAgentEvent::Type::ToolCall;
          e.toolId = b.value("id", std::string());
          e.toolName = toolName(b.value("name", std::string()));
          e.toolArgs = b.value("input", Json::object());
          _toolNames[e.toolId] = e.toolName;
          emit(e);
        }
      }
    } else if (type == "user") {
      const Json msg = j.value("message", Json::object());
      for (const auto &b : msg.value("content", Json::array())) {
        if (b.value("type", std::string()) != "tool_result")
          continue;
        PhAgentEvent e;
        e.type = PhAgentEvent::Type::ToolResult;
        e.toolId = b.value("tool_use_id", std::string());
        auto it = _toolNames.find(e.toolId);
        e.toolName = it != _toolNames.end() ? it->second : "tool";
        e.toolResult = b.value("content", Json());
        e.toolError = b.value("is_error", false);
        emit(e);
      }
    } else if (type == "result") {
      const bool isError = j.value("is_error", false) ||
                           j.value("subtype", std::string()) != "success";
      if (isError)
        emit(makeError(j.value("result", std::string("CLI agent error"))));
      PhAgentEvent usage;
      usage.type = PhAgentEvent::Type::Usage;
      usage.contextTokens = contextTokens;
      usage.outputTokens =
          j.value("usage", Json::object()).value("output_tokens", 0);
      emit(usage);
      PhAgentEvent done;
      done.type = PhAgentEvent::Type::Done;
      emit(done);
      return;
    }
  }

  stopProcess();
  if (!_cancelled.load())
    emit(makeError("CLI agent session ended unexpectedly"));
}

void PhCliAgent::runCodexTurn(const std::string &userMessage,
                              const EventCallback &callback) {
  auto events = std::make_shared<TurnEvents>();
  events->callback = callback;
  DisconnectEvents disconnect{events};
  auto emit = [events](const PhAgentEvent &event) { events->emit(event); };

  if (!prepareMcpServer()) {
    emit(makeError("failed to start MCP HTTP server for Codex"));
    return;
  }
  // Phantom projects do not have to be Git repositories.
  std::vector<std::string> args{"exec",        "--json",
                                "--sandbox",   "workspace-write",
                                "--ephemeral", "--skip-git-repo-check"};
  std::vector<PhProcess::EnvVar> env;
  const bool hasMcp = mcpServer() && mcpServer()->httpPort() != 0;
  if (hasMcp) {
    auto &server = *mcpServer();
    registerToolCalls(emit);
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.httpPort()) + "/mcp";
    std::string config =
        "mcp_servers.phantom={url=" + Json(url).dump() +
        ",enabled=true,required=true,tool_timeout_sec=600,"
        "default_tools_approval_mode=\"approve\","
        "env_http_headers={\"X-Phantom-Agent\"=\"PHANTOM_MCP_AGENT\"}";
    env.emplace_back("PHANTOM_MCP_AGENT", _agentToken);
    if (!server.authToken().empty()) {
      config += ",bearer_token_env_var=\"PHANTOM_MCP_TOKEN\"";
      env.emplace_back("PHANTOM_MCP_TOKEN", server.authToken());
    }
    config += "}";
    args.insert(args.end(), {"-c", config});
  }
  if (!_model.empty())
    args.insert(args.end(), {"--model", _model});
  if (!_systemPrompt.empty())
    args.insert(args.end(),
                {"-c", "developer_instructions=" + Json(_systemPrompt).dump()});
  args.push_back("-");

  if (!startProcess(args, {}, env)) {
    stopProcess();
    emit(makeError("failed to start Codex (is `codex` installed?)"));
    return;
  }
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = _proc;
  }
  if (!proc->write(userMessage)) {
    stopProcess();
    if (!_cancelled.load())
      emit(makeError("failed to send message to Codex"));
    return;
  }
  proc->closeStdin();

  bool done = false;
  bool failed = false;
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    if (_cancelled.load())
      break;
    if (line.empty())
      continue;
    const Json j = Json::parse(line, nullptr, false);
    if (!j.is_object()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }

    const std::string type = j.value("type", std::string());
    const Json item = j.contains("item") && j["item"].is_object()
                          ? j["item"]
                          : Json::object();
    const std::string itemType = item.value("type", std::string());

    if (hasMcp && itemType == "mcp_tool_call" &&
        item.value("server", std::string()) == "phantom")
      continue;

    if (type == "item.completed" && itemType == "agent_message") {
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::AssistantText;
      e.text = item.value("text", std::string());
      if (!e.text.empty())
        emit(e);
    } else if ((type == "item.started" || type == "item.completed") &&
               itemType.find("tool") != std::string::npos) {
      PhAgentEvent e;
      e.type = type == "item.started" ? PhAgentEvent::Type::ToolCall
                                      : PhAgentEvent::Type::ToolResult;
      e.toolId = item.value("id", std::string());
      e.toolName = item.value(
          "tool", item.value("name", item.value("tool_name", "tool")));
      if (e.toolName == "tool" && item.contains("server"))
        e.toolName = item.value("server", std::string()) + ".tool";
      e.toolArgs = item.value("arguments",
                              item.value("args", item.value("input", Json())));
      e.toolResult = item.value(
          "result", item.value("output", item.value("text", Json())));
      e.toolError =
          (e.toolResult.is_object() && e.toolResult.value("isError", false)) ||
          item.value("is_error", false) ||
          item.value("status", std::string()) == "failed";
      emit(e);
    } else if (type == "turn.failed" || type == "error") {
      failed = failed || type == "turn.failed";
      const Json error = j.value("error", Json());
      emit(makeError(j.value(
          "message", error.is_object()
                         ? error.value("message", std::string("Codex error"))
                     : error.is_string() ? error.get<std::string>()
                                         : std::string("Codex error"))));
    } else if (type == "turn.completed") {
      if (j.contains("usage") && j["usage"].is_object()) {
        PhAgentEvent usage;
        usage.type = PhAgentEvent::Type::Usage;
        usage.contextTokens = j["usage"].value("input_tokens", 0);
        usage.outputTokens = j["usage"].value("output_tokens", 0);
        emit(usage);
      }
      done = true;
    }
  }

  const int exitCode = proc->wait();
  stopProcess();
  if (_cancelled.load() || failed)
    return;
  if (exitCode != 0) {
    std::string message = "Codex exited with code " + std::to_string(exitCode);
    if (!diagnostics.empty())
      message += ": " + diagnostics;
    emit(makeError(message));
    return;
  }
  if (!done) {
    emit(makeError("Codex exited without completing the turn"));
    return;
  }
  PhAgentEvent completed;
  completed.type = PhAgentEvent::Type::Done;
  emit(completed);
}

void PhCliAgent::runAntigravityTurn(const std::string &userMessage,
                                    const EventCallback &callback) {
  auto events = std::make_shared<TurnEvents>();
  events->callback = callback;
  DisconnectEvents disconnect{events};
  auto emit = [events](const PhAgentEvent &event) { events->emit(event); };
  if (!prepareMcpServer()) {
    emit(makeError("failed to start MCP HTTP server for Antigravity"));
    return;
  }
  const bool hasMcp = mcpServer() && mcpServer()->httpPort() != 0;
  std::vector<std::string> args{"--input-format",
                                "stream-json",
                                "--output-format",
                                "stream-json",
                                "--disable-slash-commands",
                                "--print-timeout",
                                "0"};
  if (hasMcp) {
    registerToolCalls(emit);
    try {
      namespace fs = std::filesystem;
      if (_antigravityContextId.empty())
        _antigravityContextId = PhRandom::randId();
      const auto root =
          fs::temp_directory_path() / ("phantom-agy-" + _antigravityContextId);
      fs::create_directories(root);
      fs::permissions(root, fs::perms::owner_all);
      const auto plugin = root / ".agents/plugins/phantom";
      fs::create_directories(plugin);
      auto write = [](const fs::path &path, const Json &json) {
        std::ofstream file(path);
        file << json.dump();
        file.close();
        if (!file)
          throw std::runtime_error("cannot write " + path.string());
      };
      const auto &server = *mcpServer();
      Json headers = {{PhMcpServer::kAgentHeader, _agentToken}};
      if (!server.authToken().empty())
        headers["Authorization"] = "Bearer " + server.authToken();
      write(plugin / "plugin.json",
            {{"name", "phantom"}, {"description", "Phantom Studio tools"}});
      write(plugin / "mcp_config.json",
            {{"mcpServers",
              {{"phantom",
                {{"serverUrl", "http://127.0.0.1:" +
                                   std::to_string(server.httpPort()) + "/mcp"},
                 {"headers", headers}}}}}});
      args.insert(args.end(), {"--add-dir", root.string()});
    } catch (const std::exception &error) {
      stopProcess();
      emit(makeError(std::string("failed to configure Antigravity MCP: ") +
                     error.what()));
      return;
    }
  }
  if (!_model.empty())
    args.insert(args.end(), {"--model", _model});
  if (!_sessionId.empty())
    args.insert(args.end(), {"--conversation", _sessionId});
  if (!startProcess(args)) {
    stopProcess();
    emit(makeError("failed to start Antigravity CLI (is `agy` installed?)"));
    return;
  }
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = _proc;
  }
  // AGY has no system-prompt flag; carry the engine context with each prompt.
  const std::string prompt = _systemPrompt.empty()
                                 ? userMessage
                                 : _systemPrompt + "\n\n" + userMessage;
  if (!proc->writeLine(
          Json{{"event", "user"}, {"message", {{"content", prompt}}}}.dump())) {
    stopProcess();
    if (!_cancelled.load())
      emit(makeError("failed to send message to Antigravity CLI"));
    return;
  }
  proc->closeStdin();

  bool done = false;
  bool failed = false;
  bool streamed = false;
  _antigravityContextTokens = 0;
  std::unordered_map<int, PhAgentEvent> toolSteps;
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    if (_cancelled.load())
      break;
    const Json event = Json::parse(line, nullptr, false);
    if (!event.is_object()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }
    try {
      const auto type = event.value("event", std::string());
      if (type == "init") {
        _sessionId = event.value("conversation_id", _sessionId);
      } else if (type == "step_update") {
        const auto &step = event.at("step_update");
        const auto kind = step.value("step_type", std::string());
        if (kind == "agent_response") {
          PhAgentEvent delta;
          delta.type = PhAgentEvent::Type::AssistantDelta;
          delta.text = step.value("text_delta", std::string());
          if (!delta.text.empty()) {
            streamed = true;
            emit(delta);
          }
        } else if (kind == "tool" && step.contains("tool_info")) {
          const auto &info = step.at("tool_info");
          const auto name = info.value("name", step.value("tool_name", "tool"));
          if (hasMcp && name == "call_mcp_tool" &&
              info.contains("parameters") && info["parameters"].is_object() &&
              info["parameters"].value("ServerName", std::string()) ==
                  "phantom_phantom")
            continue;
          const int index = step.at("step_index").get<int>();
          auto [it, inserted] = toolSteps.try_emplace(index);
          auto &tool = it->second;
          if (inserted) {
            tool.type = PhAgentEvent::Type::ToolCall;
            tool.toolId = _sessionId + ":" + std::to_string(index);
            tool.toolName = name;
            tool.toolArgs = info.value("parameters", Json::object());
            emit(tool);
          }
          const auto state = step.value("state", std::string());
          if ((state == "DONE" || state == "ERROR" || state == "CANCELED") &&
              tool.type != PhAgentEvent::Type::ToolResult) {
            tool.type = PhAgentEvent::Type::ToolResult;
            tool.toolError = state != "DONE" || (info.contains("error") &&
                                                 !info["error"].is_null());
            tool.toolResult = tool.toolError ? info.value("error", Json(state))
                                             : info.value("output", Json());
            emit(tool);
          }
        }
      } else if (type == "result") {
        const auto &result = event.at("result");
        const auto session = result.value("conversation_id", std::string());
        if (!session.empty())
          _sessionId = session;
        if (result.value("status", std::string()) != "SUCCESS") {
          failed = true;
          emit(makeError(result.value(
              "error", "Antigravity run ended with status " +
                           result.value("status", std::string("missing")))));
          continue;
        }
        if (result.contains("denied_actions") &&
            result["denied_actions"].is_array() &&
            !result["denied_actions"].empty()) {
          failed = true;
          std::string message =
              "Antigravity CLI could not obtain tool permission: " +
              result["denied_actions"].dump();
          for (const auto &action : result["denied_actions"])
            if (action.value("action", std::string()) == "mcp") {
              message += ". For Phantom MCP, add mcp(phantom_phantom/*) to "
                         "permissions.allow in "
                         "~/.gemini/antigravity-cli/settings.json. "
                         "Phantom still asks before edits.";
              break;
            }
          emit(makeError(message));
          continue;
        }
        if (!streamed) {
          PhAgentEvent text;
          text.type = PhAgentEvent::Type::AssistantText;
          text.text = result.value("response", std::string());
          if (!text.text.empty())
            emit(text);
        }
        if (result.contains("usage") && result["usage"].is_object()) {
          const auto &usage = result["usage"];
          const int output = usage.value("output_tokens", 0);
          PhAgentEvent counts;
          counts.type = PhAgentEvent::Type::Usage;
          // Result counters are cumulative over the resumed conversation.
          counts.contextTokens = _antigravityContextTokens;
          counts.outputTokens = std::max(0, output - _antigravityOutputTokens);
          _antigravityOutputTokens = output;
          emit(counts);
        }
        done = true;
      }
      if (type == "step_update") {
        const auto &step = event.at("step_update");
        if (step.value("step_type", std::string()) == "agent_response" &&
            step.contains("usage") && step["usage"].is_object()) {
          const auto &usage = step["usage"];
          _antigravityContextTokens = usage.value("input_tokens", 0) +
                                      usage.value("cache_read_tokens", 0);
        }
      }
    } catch (const Json::exception &error) {
      failed = true;
      emit(
          makeError(std::string("invalid Antigravity event: ") + error.what()));
      break;
    }
  }
  if (failed)
    proc->terminate();
  const int exitCode = proc->wait();
  stopProcess();
  if (_cancelled.load() || failed)
    return;
  if (exitCode != 0 || !done) {
    emit(makeError("Antigravity CLI " +
                   (exitCode != 0
                        ? "exited with code " + std::to_string(exitCode)
                        : "exited without completing the turn") +
                   (diagnostics.empty() ? "" : ": " + diagnostics)));
    return;
  }
  PhAgentEvent completed;
  completed.type = PhAgentEvent::Type::Done;
  emit(completed);
}
