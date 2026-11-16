#include "PhCodexAgent.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <os/PhProcess.hpp>

#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;

void appendDiagnosticLine(std::string &diagnostics, const std::string &line) {
  if (line.empty() || diagnostics.size() > 4096)
    return;
  if (!diagnostics.empty())
    diagnostics.push_back('\n');
  diagnostics += line.substr(0, 1024);
}
} // namespace

PhCodexAgent::PhCodexAgent() : PhCliAgent(kProgram) {}

void PhCodexAgent::runTurn(const PhAgentTurn &turn,
                           const EventCallback &callback) {
  beginTurn();
  const TurnEvents events(callback);
  const auto emit = events.emitter();

  if (!prepareMcp()) {
    emit(PhAgentEvent::error("failed to start MCP HTTP server for Codex"));
    return;
  }
  // Phantom projects do not have to be Git repositories.
  std::vector<std::string> args{"exec",        "--json",
                                "--sandbox",   "workspace-write",
                                "--ephemeral", "--skip-git-repo-check"};
  std::vector<PhProcess::EnvVar> env;
  const std::string url = mcpUrl();
  if (!url.empty()) {
    const std::string &agent = registerMcpAgent({}, approvingToolCalls(emit));
    std::string config = "mcp_servers." + std::string(kMcpServerName) +
                         "={url=" + Json(url).dump() +
                         ",enabled=true,required=true,tool_timeout_sec=600,"
                         "default_tools_approval_mode=\"approve\","
                         "env_http_headers={\"" +
                         PhMcpServer::kAgentHeader +
                         "\"=\"PHANTOM_MCP_AGENT\"}";
    env.emplace_back("PHANTOM_MCP_AGENT", agent);
    if (const auto &token = mcpServer()->authToken(); !token.empty()) {
      config += ",bearer_token_env_var=\"PHANTOM_MCP_TOKEN\"";
      env.emplace_back("PHANTOM_MCP_TOKEN", token);
    }
    config += "}";
    args.insert(args.end(), {"-c", config});
  }
  if (!model().empty())
    args.insert(args.end(), {"--model", model()});
  if (!systemPrompt().empty())
    args.insert(args.end(), {"-c", "developer_instructions=" +
                                       Json(systemPrompt()).dump()});
  args.push_back("-");

  if (!startProcess(args, env)) {
    stopProcess();
    emit(PhAgentEvent::error("failed to start Codex (is `" + program() +
                             "` installed?)"));
    return;
  }
  const auto proc = process();
  // Codex takes a prompt, so what attachments can say in text is said there.
  if (!proc->write(turn.message + phAgentAttachmentsAsText(turn.attachments))) {
    stopProcess();
    if (!cancelled())
      emit(PhAgentEvent::error("failed to send message to Codex"));
    return;
  }
  proc->closeStdin();

  bool done = false;
  bool failed = false;
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    if (cancelled())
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

    // Phantom's own calls were reported as they reached the MCP server.
    if (!url.empty() && itemType == "mcp_tool_call" &&
        item.value("server", std::string()) == kMcpServerName)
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
      emit(PhAgentEvent::error(j.value(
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
  if (cancelled() || failed)
    return;
  if (exitCode != 0) {
    std::string message = "Codex exited with code " + std::to_string(exitCode);
    if (!diagnostics.empty())
      message += ": " + diagnostics;
    emit(PhAgentEvent::error(message));
    return;
  }
  if (!done) {
    emit(PhAgentEvent::error("Codex exited without completing the turn"));
    return;
  }
  PhAgentEvent completed;
  completed.type = PhAgentEvent::Type::Done;
  emit(completed);
}
