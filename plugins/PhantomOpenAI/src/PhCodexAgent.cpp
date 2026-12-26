#include "PhCodexAgent.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <core/PhBase64.hpp>
#include <math/PhRandom.hpp>
#include <os/PhProcess.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unordered_set>

namespace {
using Json = PhArchive;
namespace fs = std::filesystem;

void appendDiagnosticLine(std::string &diagnostics, const std::string &line) {
  if (line.empty() || diagnostics.size() > 4096)
    return;
  if (!diagnostics.empty())
    diagnostics.push_back('\n');
  diagnostics += line.substr(0, 1024);
}

// A turn's pictures as the files --image takes, for as long as the turn runs.
class PictureFiles {
public:
  explicit PictureFiles(const std::vector<PhAgentAttachment> &attachments) {
    for (const auto &attachment : attachments) {
      if (attachment.kind != PhAgentAttachment::Kind::Image)
        continue;
      const auto bytes = phBase64Decode(attachment.base64);
      if (!bytes)
        throw std::runtime_error(attachment.name + " is not a picture");
      if (_folder.empty()) {
        _folder =
            fs::temp_directory_path() / ("phantom-codex-" + PhRandom::randId());
        fs::create_directories(_folder);
        fs::permissions(_folder, fs::perms::owner_all);
      }
      const auto slash = attachment.mimeType.find('/');
      const auto path =
          _folder / (std::to_string(_paths.size() + 1) + "." +
                     (slash == std::string::npos
                          ? "png"
                          : attachment.mimeType.substr(slash + 1)));
      std::ofstream file(path, std::ios::binary);
      file << *bytes;
      file.close();
      if (!file)
        throw std::runtime_error("cannot write " + path.string());
      _paths.push_back(path.string());
    }
  }
  ~PictureFiles() {
    std::error_code ec;
    if (!_folder.empty())
      fs::remove_all(_folder, ec);
  }
  PictureFiles(const PictureFiles &) = delete;
  PictureFiles &operator=(const PictureFiles &) = delete;

  const std::vector<std::string> &paths() const { return _paths; }

private:
  fs::path _folder;
  std::vector<std::string> _paths;
};

// An item as a tool's card: what Codex ran, changed or looked up. False for
// one that is none (its reasoning, its plan).
bool readToolItem(const Json &item, PhAgentEvent &event) {
  const std::string type = item.value("type", std::string());
  const bool failed = item.value("status", std::string()) == "failed" ||
                      item.value("status", std::string()) == "declined";
  event.toolId = item.value("id", std::string());
  event.toolError = failed;
  if (type == "command_execution") {
    event.toolName = "shell";
    event.toolArgs =
        Json::object({{"command", item.value("command", std::string())}});
    event.toolResult = item.value("aggregated_output", std::string());
    return true;
  }
  if (type == "file_change") {
    event.toolName = "edit";
    event.toolArgs = Json::object({{"changes", item["changes"]}});
    event.toolResult = item.value("status", std::string());
    return true;
  }
  if (type == "web_search") {
    event.toolName = "web_search";
    event.toolArgs =
        Json::object({{"query", item.value("query", std::string())}});
    return true;
  }
  if (type.find("tool") == std::string::npos)
    return false;
  // The script Codex calls its tools from: it says nothing of itself, and
  // what it calls comes as items of its own.
  if (type == "tool_call" && !item.has("arguments"))
    return false;
  event.toolName =
      item.value("tool", item.value("name", item.value("tool_name", "tool")));
  if (event.toolName == "tool" && item.has("server"))
    event.toolName = item.value("server", std::string()) + ".tool";
  event.toolArgs =
      item.value("arguments", item.value("args", item.value("input", Json())));
  event.toolResult =
      item.value("result", item.value("output", item.value("text", Json())));
  event.toolError = failed ||
                    (event.toolResult.isObject() &&
                     event.toolResult.value("isError", false)) ||
                    item.value("is_error", false);
  return true;
}
} // namespace

PhCodexAgent::PhCodexAgent() : PhCliAgent(kProgram) {}

void PhCodexAgent::forgetConversation() {
  _sessionId.clear();
  _instructed.clear();
  _inputTokens = 0;
  _outputTokens = 0;
}

void PhCodexAgent::reset() {
  stopProcess();
  forgetConversation();
}

Json PhCodexAgent::saveState() const {
  if (_sessionId.empty())
    return nullptr;
  return Json::object({{"sessionId", _sessionId},
                       {"instructions", _instructed},
                       {"inputTokens", _inputTokens},
                       {"outputTokens", _outputTokens}});
}

void PhCodexAgent::restoreState(const Json &state) {
  reset();
  if (!state.isObject())
    return;
  _sessionId = state.value("sessionId", std::string());
  _instructed = state.value("instructions", std::string());
  _inputTokens = state.value("inputTokens", 0);
  _outputTokens = state.value("outputTokens", 0);
}

void PhCodexAgent::runTurn(const PhAgentTurn &turn,
                           const EventCallback &callback) {
  beginTurn();
  const TurnEvents events(callback);
  const auto emit = events.emitter();

  if (!prepareMcp()) {
    emit(PhAgentEvent::error("failed to start MCP HTTP server for Codex"));
    return;
  }
  std::unique_ptr<PictureFiles> pictures;
  try {
    pictures = std::make_unique<PictureFiles>(turn.attachments);
  } catch (const std::exception &error) {
    emit(PhAgentEvent::error(std::string("failed to hand Codex a picture: ") +
                             error.what()));
    return;
  }
  std::vector<std::string> args{"exec", "--json"};
  // --image takes every argument up to the next option.
  for (const auto &path : pictures->paths())
    args.insert(args.end(), {"--image", path});
  // Phantom projects do not have to be Git repositories.
  args.insert(args.end(),
              {"--sandbox", "workspace-write", "--skip-git-repo-check"});
  if (isCompletion())
    args.push_back("--ephemeral");
  std::vector<PhProcess::EnvVar> env;
  const std::string url = mcpUrl();
  if (!url.empty()) {
    const std::string &agent = registerMcpAgent({}, approvingToolCalls(emit));
    std::string config = "mcp_servers." + std::string(kMcpServerName) +
                         "={url=" + Json(url).toJson() +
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
                                       Json(systemPrompt()).toJson()});
  const bool resuming = !_sessionId.empty();
  if (resuming)
    args.insert(args.end(), {"resume", _sessionId});
  args.push_back("-");

  if (!startProcess(args, env)) {
    stopProcess();
    emit(PhAgentEvent::error("failed to start Codex (is `" + program() +
                             "` installed?)"));
    return;
  }
  const auto proc = process();
  // Codex takes a prompt, so what attachments can say in text is said there.
  std::string message =
      turn.message + phAgentAttachmentsAsText(turn.attachments);
  // A resumed conversation keeps the developer instructions it began with.
  if (resuming && systemPrompt() != _instructed)
    message = "<instructions>\nThese replace your earlier instructions.\n" +
              systemPrompt() + "\n</instructions>\n\n" + message;
  if (!proc->write(message)) {
    stopProcess();
    if (!cancelled())
      emit(PhAgentEvent::error("failed to send message to Codex"));
    return;
  }
  proc->closeStdin();

  bool done = false;
  bool failed = false;
  std::string sessionId;
  std::string lastError;
  std::string diagnostics;
  std::unordered_set<std::string> shown; // tool items with a card
  std::string line;
  while (proc->readLine(line)) {
    if (cancelled())
      break;
    if (line.empty())
      continue;
    const Json j = Json::fromJson(line);
    if (!j.isObject()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }

    const std::string type = j.value("type", std::string());
    const Json item = j["item"].isObject() ? j["item"] : Json::object();
    const std::string itemType = item.value("type", std::string());

    // Phantom's own calls were reported as they reached the MCP server.
    if (!url.empty() && itemType == "mcp_tool_call" &&
        item.value("server", std::string()) == kMcpServerName)
      continue;

    if (type == "thread.started") {
      sessionId = j.value("thread_id", std::string());
    } else if (type == "turn.started") {
      // Only now is there a conversation to resume.
      if (!isCompletion() && !sessionId.empty()) {
        _sessionId = sessionId;
        _instructed = systemPrompt();
      }
    } else if (type == "item.completed" && itemType == "agent_message") {
      PhAgentEvent e;
      e.type = PhAgentEvent::Type::AssistantText;
      e.text = item.value("text", std::string());
      if (!e.text.empty())
        emit(e);
    } else if (type == "item.started" || type == "item.completed") {
      PhAgentEvent e;
      if (!readToolItem(item, e))
        continue;
      // A file change is only told when it is done.
      if (shown.insert(e.toolId).second) {
        e.type = PhAgentEvent::Type::ToolCall;
        emit(e);
      }
      if (type == "item.completed") {
        e.type = PhAgentEvent::Type::ToolResult;
        emit(e);
      }
    } else if (type == "error") {
      // Also how it says that it is reconnecting; a turn that ends by one
      // says so with turn.failed or its exit code.
      lastError = j.value("message", std::string());
    } else if (type == "turn.failed") {
      failed = true;
      emit(PhAgentEvent::error(j["error"].value(
          "message",
          lastError.empty() ? std::string("Codex error") : lastError)));
    } else if (type == "turn.completed") {
      if (j["usage"].isObject()) {
        // Counted over the whole conversation, and over every request of a
        // turn: with tool calls the context reads larger than it is.
        const int input = j["usage"].value("input_tokens", 0);
        const int output = j["usage"].value("output_tokens", 0);
        PhAgentEvent usage;
        usage.type = PhAgentEvent::Type::Usage;
        usage.contextTokens = std::max(0, input - _inputTokens);
        usage.outputTokens = std::max(0, output - _outputTokens);
        _inputTokens = input;
        _outputTokens = output;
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
    std::string what = "Codex exited with code " + std::to_string(exitCode);
    if (const auto &why = lastError.empty() ? diagnostics : lastError;
        !why.empty())
      what += ": " + why;
    if (resuming && diagnostics.find("no rollout found") != std::string::npos) {
      forgetConversation();
      what = "Codex no longer has this conversation; the next message starts a "
             "new one.";
    }
    emit(PhAgentEvent::error(what));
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
