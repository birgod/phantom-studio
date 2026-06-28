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
} // namespace

PhCliAgent::PhCliAgent() = default;

PhCliAgent::~PhCliAgent() {
  _proc.reset();
  if (!_mcpConfigPath.empty()) {
    std::error_code ec;
    std::filesystem::remove(_mcpConfigPath, ec);
  }
}

void PhCliAgent::reset() {
  _proc.reset();
  _toolNames.clear();
}

bool PhCliAgent::ensureProcess() {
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
  if (!_useApiKey)
    envUnset.push_back("ANTHROPIC_API_KEY");

  return _proc->start(_program, args, {}, envUnset);
}

void PhCliAgent::runTurn(const std::string &userMessage,
                         const EventCallback &callback) {
  auto emit = [&](const PhAgentEvent &e) {
    if (callback)
      callback(e);
  };

  if (!ensureProcess()) {
    emit(makeError("failed to start Claude Code (is `claude` installed?)"));
    return;
  }

  const Json envelope = {
      {"type", "user"},
      {"message",
       {{"role", "user"},
        {"content",
         Json::array({{{"type", "text"}, {"text", userMessage}}})}}}};
  if (!_proc->writeLine(envelope.dump())) {
    emit(makeError("failed to send message to Claude Code"));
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
        emit(makeError(j.value("result", std::string("Claude Code error"))));
      PhAgentEvent done;
      done.type = PhAgentEvent::Type::Done;
      emit(done);
      return;
    }
  }

  emit(makeError("Claude Code session ended unexpectedly"));
}
