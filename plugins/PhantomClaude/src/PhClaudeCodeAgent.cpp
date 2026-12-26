#include "PhClaudeCodeAgent.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <ai/PhToolCatalog.hpp>
#include <math/PhRandom.hpp>
#include <os/PhProcess.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace {
using Json = PhArchive;

constexpr const char *kApprovalToolName = "approve_tool_use";

// Claude Code names a tool of an MCP server mcp__<server>__<tool>.
std::string toolPrefix() {
  return std::string("mcp__") + PhCliAgent::kMcpServerName + "__";
}

// Tools reached through our own MCP server are named as the catalog names
// them, so every agent reports the same tool the same way.
std::string toolName(const std::string &cliName) {
  const std::string prefix = toolPrefix();
  return cliName.starts_with(prefix) ? cliName.substr(prefix.size()) : cliName;
}

// Why a turn failed: its answer says so, or, when it did not get that far
// (a conversation that is gone), its list of errors.
std::string failureText(const Json &result) {
  std::string text = result.value("result", std::string());
  if (!text.empty())
    return text;
  for (const auto &error : result["errors"].elements())
    if (error.isString())
      text += (text.empty() ? "" : "\n") + error.asString();
  return text.empty() ? "Claude Code error" : text;
}

// Whether that is because the conversation to resume is gone. Not every
// version names the reason; all say it.
bool isGone(const std::string &reason, const std::string &text) {
  return reason == "resume_target_not_found" ||
         text.find("No conversation found with session ID") !=
             std::string::npos;
}
constexpr const char *kGoneText = "Claude Code no longer has this "
                                  "conversation; the next message starts a "
                                  "new one.";

// What --permission-prompt-tool calls before any tool that is not allowed
// outright: Phantom's own and Claude Code's (Bash, Edit) alike. The answer is
// Claude Code's decision object, as text.
// `reads` are let through by name, `catalog` (null when the agent does not see
// it) by the call: object_call both reads and edits.
PhMcpServer::AgentTool approvalTool(PhAgentBackend::ApprovalCallback approval,
                                    std::vector<std::string> reads,
                                    const PhToolCatalog *catalog) {
  PhMcpServer::AgentTool tool;
  tool.spec = Json::object(
      {{"name", kApprovalToolName},
       {"description", "Ask the Phantom Studio user whether a tool may run."},
       {"inputSchema",
        Json::object(
            {{"type", "object"},
             {"properties",
              Json::object(
                  {{"tool_name", Json::object({{"type", "string"}})},
                   {"input", Json::object({{"type", "object"}})},
                   {"tool_use_id", Json::object({{"type", "string"}})}})},
             {"required", Json::array({"tool_name", "input"})}})}});
  // A call that only reads is let through here: the CLI's allow list goes by
  // tool name, and object_call both reads and edits.
  tool.call = [approval = std::move(approval), reads = std::move(reads),
               catalog](const Json &args) {
    const std::string name = toolName(args.value("tool_name", std::string()));
    const Json input = args.value("input", Json::object());
    const bool allowed =
        std::find(reads.begin(), reads.end(), name) != reads.end() ||
        (catalog && catalog->isReadOnly(name, input)) ||
        approval({args.value("tool_use_id", std::string()), name, input});
    const Json decision =
        allowed ? Json::object({{"behavior", "allow"}, {"updatedInput", input}})
                : Json::object({{"behavior", "deny"},
                                {"message", "The user rejected this tool."}});
    return Json::object(
        {{"content", Json::array({Json::object(
                         {{"type", "text"}, {"text", decision.toJson()}})})},
         {"isError", false}});
  };
  return tool;
}
} // namespace

PhClaudeCodeAgent::PhClaudeCodeAgent() : PhCliAgent(kProgram) {}

PhClaudeCodeAgent::~PhClaudeCodeAgent() {
  stopProcess();
  if (!_mcpConfigPath.empty()) {
    std::error_code ec;
    std::filesystem::remove(_mcpConfigPath, ec);
  }
}

void PhClaudeCodeAgent::setApprovalCallback(ApprovalCallback callback) {
  const bool had = static_cast<bool>(approval());
  PhCliAgent::setApprovalCallback(std::move(callback));
  if (had != static_cast<bool>(approval()))
    stopProcess(); // whether prompts are routed is fixed at launch
  else if (!mcpAgent().empty())
    registerTools();
}

void PhClaudeCodeAgent::setTools(PhAgentTools tools) {
  const std::string before = toolsAtLaunch();
  PhCliAgent::setTools(std::move(tools));
  if (toolsAtLaunch() != before)
    stopProcess(); // the allow list is fixed at launch
  else if (!mcpAgent().empty())
    registerTools();
}

// What the allow list depends on.
std::string PhClaudeCodeAgent::toolsAtLaunch() const {
  std::string signature = tools().catalog ? "catalog" : "own";
  for (const auto &tool : tools().own)
    signature += "," + tool.name + (tool.readOnly ? "!" : "");
  return signature;
}

void PhClaudeCodeAgent::registerTools() {
  auto *server = mcpServer();
  if (!server)
    return;
  std::vector<PhMcpServer::AgentTool> protocol;
  if (approval())
    protocol.push_back(
        approvalTool(approval(), readOnlyToolNames(),
                     tools().catalog ? &server->catalog() : nullptr));
  registerMcpAgent(std::move(protocol));
}

void PhClaudeCodeAgent::reset() {
  stopProcess();
  _toolNames.clear();
  _sessionId.clear();
}

Json PhClaudeCodeAgent::saveState() const {
  if (_sessionId.empty())
    return nullptr;
  return Json::object({{"sessionId", _sessionId}});
}

void PhClaudeCodeAgent::restoreState(const Json &state) {
  stopProcess();
  _sessionId = state.isObject() ? state.value("sessionId", std::string())
                                : std::string();
}

bool PhClaudeCodeAgent::ensureProcess() {
  if (processRunning() && _launchedModel == model() &&
      _launchedSystemPrompt == systemPrompt() &&
      _launchedReplacing == replacesBuiltInAgent())
    return true;
  // Model and prompt are fixed at launch; --resume carries the conversation
  // into a process that has the new ones.
  stopProcess();
  _launchedModel = model();
  _launchedSystemPrompt = systemPrompt();
  _launchedReplacing = replacesBuiltInAgent();

  std::vector<std::string> args{"-p",          "--input-format",
                                "stream-json", "--output-format",
                                "stream-json", "--include-partial-messages",
                                "--verbose"};

  if (mcpServer()) {
    if (!prepareMcp())
      return false;
    // The server shows this agent only what it may see, so without approvals
    // its whole server is allowed.
    registerTools();
    std::string allowedTools = "mcp__" + std::string(kMcpServerName);
    if (approval()) {
      // Reads go straight through; everything else asks.
      allowedTools.clear();
      for (const auto &name : readOnlyToolNames()) {
        if (!allowedTools.empty())
          allowedTools.push_back(',');
        allowedTools += toolPrefix() + name;
      }
      args.push_back("--permission-prompt-tool");
      args.push_back(toolPrefix() + kApprovalToolName);
    }

    namespace fs = std::filesystem;
    _mcpConfigPath =
        (fs::temp_directory_path() /
         ("phantom-mcp-" + std::to_string(reinterpret_cast<uintptr_t>(this)) +
          ".json"))
            .string();
    const Json config = Json::object(
        {{"mcpServers",
          Json::object(
              {{kMcpServerName, Json::object({{"type", "http"},
                                              {"url", mcpUrl()},
                                              {"headers", mcpHeaders()}})}})}});
    std::ofstream(_mcpConfigPath) << config.toJson();

    args.insert(args.end(), {"--strict-mcp-config", "--mcp-config",
                             _mcpConfigPath, "--allowedTools", allowedTools});
  }

  if (replacesBuiltInAgent())
    // Its user's settings (hooks, permissions, extra folders) and the coding
    // tools are the assistant's; the engine's tools come over MCP.
    args.insert(args.end(), {"--setting-sources", "", "--tools", ""});
  if (!model().empty())
    args.insert(args.end(), {"--model", model()});
  if (!systemPrompt().empty())
    args.insert(args.end(), {replacesBuiltInAgent() ? "--system-prompt"
                                                    : "--append-system-prompt",
                             systemPrompt()});
  if (!_sessionId.empty())
    args.insert(args.end(), {"--resume", _sessionId});
  if (isCompletion())
    args.push_back("--no-session-persistence");

  // Without the key Claude Code uses its own login.
  return startProcess(args, {}, {"ANTHROPIC_API_KEY"});
}

void PhClaudeCodeAgent::runTurn(const PhAgentTurn &turn,
                                const EventCallback &callback) {
  beginTurn();
  auto emit = [&](const PhAgentEvent &e) {
    if (callback)
      callback(e);
  };

  if (!ensureProcess()) {
    emit(PhAgentEvent::error("failed to start Claude Code (is `" + program() +
                             "` installed?)"));
    return;
  }
  const auto proc = process();
  if (!proc)
    return; // cancelled while starting

  Json content = Json::array({Json::object(
      {{"type", "text"},
       {"text", turn.message + phAgentAttachmentsAsText(turn.attachments)}})});
  for (const auto &attachment : turn.attachments) {
    if (attachment.kind == PhAgentAttachment::Kind::Image)
      content.push(Json::object(
          {{"type", "image"},
           {"source", Json::object({{"type", "base64"},
                                    {"media_type", attachment.mimeType},
                                    {"data", attachment.base64}})}}));
    else if (attachment.kind == PhAgentAttachment::Kind::Document)
      content.push(Json::object(
          {{"type", "document"},
           {"title", attachment.name},
           {"source", Json::object({{"type", "base64"},
                                    {"media_type", attachment.mimeType},
                                    {"data", attachment.base64}})}}));
  }
  const Json envelope = Json::object(
      {{"type", "user"},
       {"message",
        Json::object({{"role", "user"}, {"content", std::move(content)}})}});
  // This fails when Claude Code ended without reading it: what it left to read
  // and its exit code then say why.
  proc->writeLine(envelope.toJson());

  const bool resuming = !_sessionId.empty();
  // With partial messages the text arrives twice: as deltas, then inside the
  // finished message. Deltas win; the message only contributes tool uses.
  bool streamedText = false;
  int contextTokens = 0;
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    if (line.empty())
      continue;
    bool ok = false;
    const Json j = Json::fromJson(line, &ok);
    if (!ok || !j.isObject()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }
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
      for (const auto &b : msg["content"].elements()) {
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
      for (const auto &b : msg["content"].elements()) {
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
      if (isError) {
        std::string why = failureText(j);
        if (resuming &&
            isGone(j.value("startup_failure_reason", std::string()), why)) {
          reset();
          why = kGoneText;
        }
        emit(PhAgentEvent::error(why));
      }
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

  proc->closeStdin(); // nothing more to wait for
  const int exitCode = proc->wait();
  stopProcess();
  if (cancelled())
    return;
  if (resuming && exitCode != 0 && isGone({}, diagnostics)) {
    reset();
    emit(PhAgentEvent::error(kGoneText));
  } else {
    emit(PhAgentEvent::error(
        "Claude Code " +
        (exitCode != 0 ? "exited with code " + std::to_string(exitCode)
                       : std::string("exited without completing the turn")) +
        (diagnostics.empty() ? "" : ": " + diagnostics)));
  }
}
