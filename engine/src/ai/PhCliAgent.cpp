#include "PhCliAgent.hpp"
#include "PhProcess.hpp"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;

PhAgentEvent makeError(const std::string &text) {
  PhAgentEvent e;
  e.type = PhAgentEvent::Type::Error;
  e.text = text;
  return e;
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
  _proc.reset();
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
  if (_config.program.empty()) {
    if (_config.protocol == PhCliAgentConfig::Protocol::CodexExecJson)
      _config.program = "codex";
    else if (_config.protocol == PhCliAgentConfig::Protocol::AntigravityPrint)
      _config.program = "agy";
    else
      _config.program = "claude";
  }
  _proc.reset();
  _toolNames.clear();
}

void PhCliAgent::reset() {
  _proc.reset();
  _toolNames.clear();
}

bool PhCliAgent::ensureClaudeProcess() {
  if (_proc && _proc->isRunning())
    return true;
  _proc = std::make_unique<PhProcess>();

  namespace fs = std::filesystem;
  _mcpConfigPath =
      (fs::temp_directory_path() /
       ("phantom-mcp-" + std::to_string(reinterpret_cast<uintptr_t>(this)) +
        ".json"))
          .string();
  {
    std::ofstream out(_mcpConfigPath);
    out << R"({"mcpServers":{"phantom":{"type":"http","url":")" << _mcpUrl
        << R"("}}})";
  }

  std::vector<std::string> args{"-p",
                                "--input-format",
                                "stream-json",
                                "--output-format",
                                "stream-json",
                                "--verbose",
                                "--strict-mcp-config",
                                "--mcp-config",
                                _mcpConfigPath,
                                "--allowedTools",
                                "mcp__phantom"};
  if (!_model.empty()) {
    args.push_back("--model");
    args.push_back(_model);
  }

  std::vector<std::string> envUnset;
  if (!_config.useApiKey)
    envUnset.push_back("ANTHROPIC_API_KEY");

  return _proc->start(_config.program, args, {}, envUnset);
}

void PhCliAgent::runTurn(const std::string &userMessage,
                         const EventCallback &callback) {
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
  runClaudeTurn(userMessage, callback);
}

void PhCliAgent::runClaudeTurn(const std::string &userMessage,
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

  const Json envelope = {
      {"type", "user"},
      {"message",
       {{"role", "user"},
        {"content",
         Json::array({{{"type", "text"}, {"text", userMessage}}})}}}};
  if (!_proc->writeLine(envelope.dump())) {
    emit(makeError("failed to send message to CLI agent"));
    return;
  }

  std::string line;
  while (_proc->readLine(line)) {
    if (line.empty())
      continue;
    const Json j = Json::parse(line, nullptr, false);
    if (j.is_discarded())
      continue;
    const std::string type = j.value("type", std::string());

    if (type == "assistant") {
      const Json msg = j.value("message", Json::object());
      for (const auto &b : msg.value("content", Json::array())) {
        const std::string bt = b.value("type", std::string());
        if (bt == "text") {
          PhAgentEvent e;
          e.type = PhAgentEvent::Type::AssistantText;
          e.text = b.value("text", std::string());
          if (!e.text.empty())
            emit(e);
        } else if (bt == "tool_use") {
          const std::string id = b.value("id", std::string());
          PhAgentEvent e;
          e.type = PhAgentEvent::Type::ToolCall;
          e.toolName = b.value("name", std::string());
          e.toolArgs = b.value("input", Json::object());
          _toolNames[id] = e.toolName;
          emit(e);
        }
      }
    } else if (type == "user") {
      const Json msg = j.value("message", Json::object());
      for (const auto &b : msg.value("content", Json::array())) {
        if (b.value("type", std::string()) != "tool_result")
          continue;
        const std::string id = b.value("tool_use_id", std::string());
        PhAgentEvent e;
        e.type = PhAgentEvent::Type::ToolResult;
        auto it = _toolNames.find(id);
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
      PhAgentEvent done;
      done.type = PhAgentEvent::Type::Done;
      emit(done);
      return;
    }
  }

  emit(makeError("CLI agent session ended unexpectedly"));
}

void PhCliAgent::runCodexTurn(const std::string &userMessage,
                              const EventCallback &callback) {
  auto emit = [&](const PhAgentEvent &e) {
    if (callback)
      callback(e);
  };

  _proc = std::make_unique<PhProcess>();
  std::vector<std::string> args{"exec",
                                "--json",
                                "--sandbox",
                                "workspace-write",
                                "--ephemeral",
                                "-c",
                                "mcp_servers.phantom.url=\"" + _mcpUrl + "\"",
                                "-c",
                                "mcp_servers.phantom.enabled=true",
                                "-c",
                                "mcp_servers.phantom.default_tools_approval_"
                                "mode=\"auto\""};
  if (!_model.empty()) {
    args.push_back("--model");
    args.push_back(_model);
  }
  args.push_back(userMessage);

  if (!_proc->start(_config.program, args)) {
    emit(makeError("failed to start Codex (is `codex` installed?)"));
    return;
  }
  _proc->closeStdin();

  bool done = false;
  std::string diagnostics;
  std::string line;
  while (_proc->readLine(line)) {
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

  const int exitCode = _proc->wait();
  _proc.reset();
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

  _proc = std::make_unique<PhProcess>();
  std::vector<std::string> args{"--print", userMessage, "--print-timeout", "5m",
                                "--dangerously-skip-permissions"};
  if (!_model.empty()) {
    args.push_back("--model");
    args.push_back(_model);
  }

  if (!_proc->start(_config.program, args)) {
    emit(makeError("failed to start Antigravity CLI (is `agy` installed?)"));
    return;
  }
  _proc->closeStdin();

  std::string text;
  std::string line;
  while (_proc->readLine(line)) {
    if (!text.empty())
      text.push_back('\n');
    text += line;
  }

  const int exitCode = _proc->wait();
  _proc.reset();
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
