#include "PhAntigravityAgent.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <math/PhRandom.hpp>
#include <os/PhProcess.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

// How AGY names the server our plugin folder declares: <plugin>_<server>.
const std::string kServerName =
    std::string(PhCliAgent::kMcpServerName) + "_" + PhCliAgent::kMcpServerName;

fs::path contextFolder(const std::string &id) {
  return fs::temp_directory_path() / ("phantom-agy-" + id);
}

void appendDiagnosticLine(std::string &diagnostics, const std::string &line) {
  if (line.empty() || diagnostics.size() > 4096)
    return;
  if (!diagnostics.empty())
    diagnostics.push_back('\n');
  diagnostics += line.substr(0, 1024);
}
} // namespace

PhAntigravityAgent::PhAntigravityAgent() : PhCliAgent(kProgram) {}

PhAntigravityAgent::~PhAntigravityAgent() {
  stopProcess();
  clearContext();
}

void PhAntigravityAgent::clearContext() {
  if (_contextId.empty())
    return;
  std::error_code ec;
  fs::remove_all(contextFolder(_contextId), ec);
  _contextId.clear();
}

void PhAntigravityAgent::reset() {
  stopProcess();
  clearContext();
  _sessionId.clear();
  _outputTokens = 0;
  _contextTokens = 0;
}

Json PhAntigravityAgent::saveState() const {
  if (_sessionId.empty())
    return nullptr;
  Json state = {{"sessionId", _sessionId}, {"outputTokens", _outputTokens}};
  if (!_contextId.empty())
    state["contextId"] = _contextId;
  return state;
}

void PhAntigravityAgent::restoreState(const Json &state) {
  stopProcess();
  clearContext();
  const auto context = state.is_object()
                           ? state.value("contextId", std::string())
                           : std::string();
  // It names a folder that gets deleted, so only what we would have made.
  if (!context.empty() && context.size() <= 64 &&
      context.find_first_not_of("0123456789abcdefABCDEF-") == std::string::npos)
    _contextId = context;
  _sessionId = state.is_object() ? state.value("sessionId", std::string())
                                 : std::string();
  _outputTokens = state.is_object() ? state.value("outputTokens", 0) : 0;
  _contextTokens = 0;
}

void PhAntigravityAgent::runTurn(const PhAgentTurn &turn,
                                 const EventCallback &callback) {
  beginTurn();
  const TurnEvents events(callback);
  const auto emit = events.emitter();

  for (const auto &attachment : turn.attachments)
    if (attachment.kind == PhAgentAttachment::Kind::Image ||
        attachment.kind == PhAgentAttachment::Kind::Document) {
      emit(PhAgentEvent::error("Antigravity CLI stream input supports text "
                               "only; use Gemini API for images and PDFs"));
      return;
    }
  if (!prepareMcp()) {
    emit(
        PhAgentEvent::error("failed to start MCP HTTP server for Antigravity"));
    return;
  }
  const bool hasMcp = !mcpUrl().empty();
  std::vector<std::string> args{"--input-format",
                                "stream-json",
                                "--output-format",
                                "stream-json",
                                "--disable-slash-commands",
                                "--print-timeout",
                                "0"};
  if (hasMcp) {
    registerMcpAgent({}, approvingToolCalls(emit));
    try {
      if (_contextId.empty())
        _contextId = PhRandom::randId();
      const auto root = contextFolder(_contextId);
      fs::create_directories(root);
      fs::permissions(root, fs::perms::owner_all);
      const auto plugin = root / ".agents/plugins" / kMcpServerName;
      fs::create_directories(plugin);
      auto write = [](const fs::path &path, const Json &json) {
        std::ofstream file(path);
        file << json.dump();
        file.close();
        if (!file)
          throw std::runtime_error("cannot write " + path.string());
      };
      write(plugin / "plugin.json", {{"name", kMcpServerName},
                                     {"description", "Phantom Studio tools"}});
      write(plugin / "mcp_config.json",
            {{"mcpServers",
              {{kMcpServerName,
                {{"serverUrl", mcpUrl()}, {"headers", mcpHeaders()}}}}}});
      args.insert(args.end(), {"--add-dir", root.string()});
    } catch (const std::exception &error) {
      stopProcess();
      emit(PhAgentEvent::error(
          std::string("failed to configure Antigravity MCP: ") + error.what()));
      return;
    }
  }
  if (!model().empty())
    args.insert(args.end(), {"--model", model()});
  if (!_sessionId.empty())
    args.insert(args.end(), {"--conversation", _sessionId});
  if (!startProcess(args)) {
    stopProcess();
    emit(PhAgentEvent::error("failed to start Antigravity CLI (is `" +
                             program() + "` installed?)"));
    return;
  }
  const auto proc = process();
  // AGY has no system-prompt flag; carry the engine context with each prompt.
  const std::string message =
      turn.message + phAgentAttachmentsAsText(turn.attachments);
  const std::string prompt =
      systemPrompt().empty() ? message : systemPrompt() + "\n\n" + message;
  if (!proc->writeLine(
          Json{{"event", "user"}, {"message", {{"content", prompt}}}}.dump())) {
    stopProcess();
    if (!cancelled())
      emit(PhAgentEvent::error("failed to send message to Antigravity CLI"));
    return;
  }
  proc->closeStdin();

  bool done = false;
  bool failed = false;
  bool streamed = false;
  _contextTokens = 0;
  std::unordered_map<int, PhAgentEvent> toolSteps;
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    if (cancelled())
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
          if (step.contains("usage") && step["usage"].is_object()) {
            const auto &usage = step["usage"];
            _contextTokens = usage.value("input_tokens", 0) +
                             usage.value("cache_read_tokens", 0);
          }
        } else if (kind == "tool" && step.contains("tool_info")) {
          const auto &info = step.at("tool_info");
          const auto name = info.value("name", step.value("tool_name", "tool"));
          // Phantom's own calls were reported as they reached the MCP server.
          if (hasMcp && name == "call_mcp_tool" &&
              info.contains("parameters") && info["parameters"].is_object() &&
              info["parameters"].value("ServerName", std::string()) ==
                  kServerName)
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
          emit(PhAgentEvent::error(result.value(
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
              message += ". For Phantom MCP, add mcp(" + kServerName +
                         "/*) to permissions.allow in "
                         "~/.gemini/antigravity-cli/settings.json. "
                         "Phantom still asks before edits.";
              break;
            }
          emit(PhAgentEvent::error(message));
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
          counts.contextTokens = _contextTokens;
          counts.outputTokens = std::max(0, output - _outputTokens);
          _outputTokens = output;
          emit(counts);
        }
        done = true;
      }
    } catch (const Json::exception &error) {
      failed = true;
      emit(PhAgentEvent::error(std::string("invalid Antigravity event: ") +
                               error.what()));
      break;
    }
  }
  if (failed)
    proc->terminate();
  const int exitCode = proc->wait();
  stopProcess();
  if (cancelled() || failed)
    return;
  if (exitCode != 0 || !done) {
    emit(PhAgentEvent::error(
        "Antigravity CLI " +
        (exitCode != 0 ? "exited with code " + std::to_string(exitCode)
                       : std::string("exited without completing the turn")) +
        (diagnostics.empty() ? "" : ": " + diagnostics)));
    return;
  }
  PhAgentEvent completed;
  completed.type = PhAgentEvent::Type::Done;
  emit(completed);
}
