#include "PhCliAgent.hpp"
#include "PhEngine.hpp"
#include "PhMcpServer.hpp"
#include "PhProcess.hpp"
#include "PhRandom.hpp"
#include "PhToolCatalog.hpp"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;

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
  if (!_agentToken.empty())
    if (auto *server = mcpServer())
      server->setApprovalHandler(_agentToken, {});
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
  else if (_approval && !_agentToken.empty())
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

void PhCliAgent::reset() {
  stopProcess();
  _toolNames.clear();
  _sessionId.clear();
}

void PhCliAgent::cancel() {
  _cancelled.store(true);
  std::lock_guard lock(_procMutex);
  if (_proc)
    _proc->terminate();
}

Json PhCliAgent::saveState() const {
  if (_sessionId.empty())
    return nullptr;
  return {{"sessionId", _sessionId}};
}

void PhCliAgent::restoreState(const Json &state) {
  stopProcess();
  _sessionId = state.is_object() ? state.value("sessionId", std::string())
                                 : std::string();
}

PhMcpServer *PhCliAgent::mcpServer() const {
  return _mcpServer ? _mcpServer
                    : PhEngine::getInstance().getSubsystem<PhMcpServer>();
}

bool PhCliAgent::startProcess(const std::vector<std::string> &args,
                              const std::vector<std::string> &envUnset) {
  auto proc = std::make_shared<PhProcess>();
  if (!proc->start(_config.program, args, {}, envUnset, _workingDirectory))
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
  }
  if (proc && proc->isRunning())
    proc->terminate();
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
    if (server->httpPort() == 0)
      server->serveHttp(0); // the CLI can only reach tools over HTTP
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
        : _config.protocol == PhCliAgentConfig::Protocol::AntigravityPrint
            ? "agy"
            : "claude";
  if (_config.protocol == PhCliAgentConfig::Protocol::CodexExecJson) {
    runCodexTurn(userMessage, callback);
    return;
  }
  if (_config.protocol == PhCliAgentConfig::Protocol::AntigravityPrint) {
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
  auto emit = [&](const PhAgentEvent &e) {
    if (callback)
      callback(e);
  };

  std::vector<std::string> args{"exec", "--json", "--sandbox",
                                "workspace-write", "--ephemeral"};
  if (PhMcpServer *server = mcpServer(); server && server->httpPort() != 0) {
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server->httpPort()) + "/mcp";
    args.insert(args.end(),
                {"-c", "mcp_servers.phantom.url=\"" + url + "\"", "-c",
                 "mcp_servers.phantom.enabled=true", "-c",
                 "mcp_servers.phantom.default_tools_approval_mode=\"auto\""});
  }
  if (!_model.empty())
    args.insert(args.end(), {"--model", _model});
  args.push_back(userMessage);

  if (!startProcess(args)) {
    emit(makeError("failed to start Codex (is `codex` installed?)"));
    return;
  }
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = _proc;
  }
  proc->closeStdin();

  bool done = false;
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    if (line.empty())
      continue;
    const Json j = Json::parse(line, nullptr, false);
    if (j.is_discarded()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }

    const std::string type = j.value("type", std::string());
    const Json item = j.value("item", Json::object());
    const std::string itemType = item.value("type", std::string());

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
      e.toolName = item.value("name", item.value("tool_name", "tool"));
      if (e.toolName == "tool" && item.contains("server"))
        e.toolName = item.value("server", std::string()) + ".tool";
      e.toolArgs = item.value("arguments",
                              item.value("args", item.value("input", Json())));
      e.toolResult = item.value(
          "result", item.value("output", item.value("text", Json())));
      e.toolError = item.value("is_error", false) ||
                    item.value("status", std::string()) == "failed";
      emit(e);
    } else if (type == "turn.failed" || type == "error") {
      emit(makeError(j.value("message", j.value("error", "Codex error"))));
    } else if (type == "turn.completed") {
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::Done;
      emit(e);
      done = true;
    }
  }

  const int exitCode = proc->wait();
  stopProcess();
  if (_cancelled.load())
    return;
  if (exitCode != 0) {
    std::string message = "Codex exited with code " + std::to_string(exitCode);
    if (!diagnostics.empty())
      message += ": " + diagnostics;
    emit(makeError(message));
    return;
  }
  if (!done) {
    PhAgentEvent e;
    e.type = PhAgentEvent::Type::Done;
    emit(e);
  }
}

void PhCliAgent::runAntigravityTurn(const std::string &userMessage,
                                    const EventCallback &callback) {
  auto emit = [&](const PhAgentEvent &e) {
    if (callback)
      callback(e);
  };

  std::vector<std::string> args{"--print", userMessage, "--print-timeout", "5m",
                                "--dangerously-skip-permissions"};
  if (!_model.empty())
    args.insert(args.end(), {"--model", _model});

  if (!startProcess(args)) {
    emit(makeError("failed to start Antigravity CLI (is `agy` installed?)"));
    return;
  }
  std::shared_ptr<PhProcess> proc;
  {
    std::lock_guard lock(_procMutex);
    proc = _proc;
  }
  proc->closeStdin();

  std::string text;
  std::string line;
  while (proc->readLine(line)) {
    if (!text.empty())
      text.push_back('\n');
    text += line;
  }

  const int exitCode = proc->wait();
  stopProcess();
  if (_cancelled.load())
    return;
  if (exitCode != 0) {
    std::string message =
        "Antigravity CLI exited with code " + std::to_string(exitCode);
    if (!text.empty())
      message += ": " + text;
    emit(makeError(message));
    return;
  }

  if (!text.empty()) {
    PhAgentEvent e;
    e.type = PhAgentEvent::Type::AssistantText;
    e.text = text;
    emit(e);
  }
  PhAgentEvent done;
  done.type = PhAgentEvent::Type::Done;
  emit(done);
}
