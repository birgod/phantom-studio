#include "PhAntigravityAgent.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <math/PhRandom.hpp>
#include <os/PhProcess.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace {
using Json = PhArchive;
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
  Json state = Json::object(
      {{"sessionId", _sessionId}, {"outputTokens", _outputTokens}});
  if (!_contextId.empty())
    state["contextId"] = _contextId;
  return state;
}

void PhAntigravityAgent::restoreState(const Json &state) {
  stopProcess();
  clearContext();
  const auto context = state.isObject()
                           ? state.value("contextId", std::string())
                           : std::string();
  // It names a folder that gets deleted, so only what we would have made.
  if (!context.empty() && context.size() <= 64 &&
      context.find_first_not_of("0123456789abcdefABCDEF-") == std::string::npos)
    _contextId = context;
  _sessionId = state.isObject() ? state.value("sessionId", std::string())
                                : std::string();
  _outputTokens = state.isObject() ? state.value("outputTokens", 0) : 0;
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
  // --no-server: a shared server, where the user has one, would outlive the
  // process that cancel() ends and go on with the turn.
  std::vector<std::string> args{"--no-server",     "--input-format",
                                "stream-json",     "--output-format",
                                "stream-json",     "--disable-slash-commands",
                                "--print-timeout", "0"};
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
        file << json.toJson();
        file.close();
        if (!file)
          throw std::runtime_error("cannot write " + path.string());
      };
      write(plugin / "plugin.json",
            Json::object({{"name", kMcpServerName},
                          {"description", "Phantom Studio tools"}}));
      write(
          plugin / "mcp_config.json",
          Json::object(
              {{"mcpServers",
                Json::object({{kMcpServerName,
                               Json::object({{"serverUrl", mcpUrl()},
                                             {"headers", mcpHeaders()}})}})}}));
      // Without a rule a print-mode run refuses every MCP call. Phantom asks
      // for its own; the user's deny rules still win over this one.
      const Json settings = Json::object(
          {{"permissions",
            Json::object(
                {{"allow", Json::array({"mcp(" + kServerName + "/*)"})}})}});
      args.insert(args.end(), {"--add-dir", root.string(), "--settings",
                               settings.toJson()});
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
          Json::object({{"event", "user"},
                        {"message", Json::object({{"content", prompt}})}})
              .toJson())) {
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
  // An event that is JSON but not the shape the CLI writes ends the turn.
  const auto invalid = [&](const std::string &why) {
    failed = true;
    emit(PhAgentEvent::error("invalid Antigravity event: " + why));
  };
  while (proc->readLine(line)) {
    if (cancelled())
      break;
    const Json event = Json::fromJson(line);
    if (!event.isObject()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }
    const auto type = event.value("event", std::string());
    if (type == "init") {
      _sessionId = event.value("conversation_id", _sessionId);
    } else if (type == "step_update") {
      const Json &step = event["step_update"];
      if (!step.isObject()) {
        invalid("step_update is not an object");
        break;
      }
      const auto kind = step.value("step_type", std::string());
      if (kind == "agent_response") {
        PhAgentEvent delta;
        delta.type = PhAgentEvent::Type::AssistantDelta;
        delta.text = step.value("text_delta", std::string());
        if (!delta.text.empty()) {
          streamed = true;
          emit(delta);
        }
        if (step["usage"].isObject()) {
          const auto &usage = step["usage"];
          _contextTokens = usage.value("input_tokens", 0) +
                           usage.value("cache_read_tokens", 0);
        }
      } else if (kind == "tool" && step.has("tool_info")) {
        const Json &info = step["tool_info"];
        const auto name = info.value("name", step.value("tool_name", "tool"));
        // Phantom's own calls were reported as they reached the MCP server.
        if (hasMcp && name == "call_mcp_tool" &&
            info["parameters"].value("ServerName", std::string()) ==
                kServerName)
          continue;
        if (!step["step_index"].isInt()) {
          invalid("a tool step without a step_index");
          break;
        }
        const int index = step["step_index"].as<int>();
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
          tool.toolError = state != "DONE" || !info["error"].isNull();
          tool.toolResult = tool.toolError ? info.value("error", Json(state))
                                           : info.value("output", Json());
          emit(tool);
        }
      }
    } else if (type == "result") {
      const Json &result = event["result"];
      if (!result.isObject()) {
        invalid("result is not an object");
        break;
      }
      const auto session = result.value("conversation_id", std::string());
      if (!session.empty())
        _sessionId = session;
      if (result.value("status", std::string()) != "SUCCESS") {
        failed = true;
        const auto error = result.value(
            "error", "Antigravity run ended with status " +
                         result.value("status", std::string("missing")));
        if (error.find("conversation \"" + _sessionId + "\" not found") !=
            std::string::npos) {
          _sessionId.clear();
          _outputTokens = 0;
          emit(PhAgentEvent::error("Antigravity CLI no longer has this "
                                   "conversation; the next message starts a "
                                   "new one."));
        } else {
          emit(PhAgentEvent::error(error));
        }
        continue;
      }
      // A refused tool has its card. It is the turn's failure only when that
      // left nothing to say.
      if (!streamed && result.value("response", std::string()).empty() &&
          result["denied_actions"].isArray() &&
          !result["denied_actions"].empty()) {
        failed = true;
        emit(PhAgentEvent::error(
            "Antigravity CLI could not obtain tool permission: " +
            result["denied_actions"].toJson()));
        continue;
      }
      if (!streamed) {
        PhAgentEvent text;
        text.type = PhAgentEvent::Type::AssistantText;
        text.text = result.value("response", std::string());
        if (!text.text.empty())
          emit(text);
      }
      if (result["usage"].isObject()) {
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
