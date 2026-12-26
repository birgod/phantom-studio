#include "PhOpenCodeAgent.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <math/PhRandom.hpp>
#include <os/PhProcess.hpp>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace {
using Json = PhArchive;
namespace fs = std::filesystem;

// The agent our configuration defines, and the session's mode.
constexpr const char *kAgentName = "phantom";
constexpr int kAuthRequired = -32000;
constexpr int kMethodNotFound = -32601;

// OpenCode names a tool of an MCP server <server>_<tool>.
std::string enginePrefix() {
  return std::string(PhCliAgent::kMcpServerName) + "_";
}

Json rule(const std::string &action, const std::string &effect) {
  return Json::object(
      {{"action", action}, {"resource", "*"}, {"effect", effect}});
}

Json textBlock(const std::string &text) {
  return Json::object({{"type", "text"}, {"text", text}});
}

// OpenCode runs a message that begins with "/" as a command, which answers
// nothing here.
std::string asMessage(const std::string &text) {
  const auto first = text.find_first_not_of(" \t\r\n");
  return first != std::string::npos && text[first] == '/'
             ? "<message>\n" + text + "\n</message>"
             : text;
}

// What a tool answered: its text, or the record where there is none.
Json toolOutput(const Json &update) {
  std::string text;
  for (const auto &block : update["content"].elements())
    if (block.value("type", std::string()) == "content")
      text += block["content"].value("text", std::string());
  return text.empty() ? update.value("rawOutput", Json()) : Json(text);
}

// A tool call as it comes in: named once, its input and state in updates.
struct ToolCard {
  PhAgentEvent event;
  bool shown = false;
  bool done = false;
};
} // namespace

PhOpenCodeAgent::PhOpenCodeAgent() : PhCliAgent(kProgram) {}

PhOpenCodeAgent::~PhOpenCodeAgent() {
  stopProcess();
  removeInstructions();
}

void PhOpenCodeAgent::detach() {
  stopProcess();
  _attached = false;
}

void PhOpenCodeAgent::removeInstructions() {
  std::error_code ec;
  if (!_instructionsPath.empty())
    fs::remove(_instructionsPath, ec);
  _instructionsPath.clear();
}

void PhOpenCodeAgent::reset() {
  detach();
  removeInstructions();
  _sessionId.clear();
}

Json PhOpenCodeAgent::saveState() const {
  if (_sessionId.empty())
    return nullptr;
  return Json::object({{"sessionId", _sessionId}});
}

void PhOpenCodeAgent::restoreState(const Json &state) {
  reset();
  if (state.isObject())
    _sessionId = state.value("sessionId", std::string());
}

Json PhOpenCodeAgent::request(const std::string &method, const Json &params,
                              const Incoming &incoming) {
  const auto proc = process();
  const int id = ++_nextId;
  if (!proc)
    throw std::runtime_error("OpenCode is not running");
  // This fails when OpenCode ended without reading it: what it left to read
  // and its exit code then say why.
  proc->writeLine(Json::object({{"jsonrpc", "2.0"},
                                {"id", id},
                                {"method", method},
                                {"params", params}})
                      .toJson());
  std::string diagnostics;
  std::string line;
  while (proc->readLine(line)) {
    const Json message = Json::fromJson(line);
    if (!message.isObject()) {
      appendDiagnosticLine(diagnostics, line);
      continue;
    }
    if (message.has("method")) {
      const auto asked = message.value("method", std::string());
      if (asked == "session/update") {
        if (incoming.update)
          incoming.update(message["params"]["update"]);
      } else if (asked == "session/request_permission") {
        answerPermission(message, incoming);
      } else if (message.has("id")) {
        proc->writeLine(
            Json::object(
                {{"jsonrpc", "2.0"},
                 {"id", message["id"]},
                 {"error", Json::object({{"code", kMethodNotFound},
                                         {"message", "Not supported"}})}})
                .toJson());
      }
      continue;
    }
    if (message.value("id", 0) != id)
      continue;
    if (!message.has("error"))
      return message.value("result", Json::object());
    const Json &error = message["error"];
    std::string what = error.value("message", std::string("unknown error"));
    if (error.value("code", 0) == kAuthRequired)
      what += " (run `opencode auth login` in a terminal)";
    throw std::runtime_error(what);
  }
  proc->closeStdin(); // nothing more to wait for
  const int exitCode = proc->wait();
  throw std::runtime_error("OpenCode " +
                           (exitCode != 0
                                ? "exited with code " + std::to_string(exitCode)
                                : std::string("exited without answering")) +
                           (diagnostics.empty() ? "" : ": " + diagnostics));
}

void PhOpenCodeAgent::answerPermission(const Json &asked,
                                       const Incoming &incoming) {
  const bool allowed =
      incoming.permission && incoming.permission(asked["params"]["toolCall"]);
  // Once only: what is always allowed is the panel's to remember.
  const std::string kind = allowed ? "allow_once" : "reject_once";
  Json outcome = Json::object({{"outcome", "cancelled"}});
  for (const auto &option : asked["params"]["options"].elements())
    if (option.value("kind", std::string()) == kind)
      outcome =
          Json::object({{"outcome", "selected"},
                        {"optionId", option.value("optionId", std::string())}});
  if (const auto proc = process())
    proc->writeLine(
        Json::object({{"jsonrpc", "2.0"},
                      {"id", asked["id"]},
                      {"result", Json::object({{"outcome", outcome}})}})
            .toJson());
}

// Whether there is anything of the engine's for it to call.
bool PhOpenCodeAgent::reachesEngine() const {
  return mcpServer() && (tools().catalog || !tools().own.empty());
}

// Laid over the user's own configuration, whose providers and servers it
// needs. An agent's rules come after the general ones and the last match wins,
// so what is asked here is asked whatever the project allows.
Json PhOpenCodeAgent::configuration() {
  Json agent = Json::object(
      {{"mode", "primary"}, {"description", "Phantom Studio's agent"}});
  // An automation would run commands after the turn, with nobody to ask.
  Json config =
      Json::object({{"default_agent", kAgentName}, {"automations", false}});
  Json rules = Json::array();
  if (replacesBuiltInAgent()) {
    // `system` takes the place of the coding assistant's prompt; an empty one
    // would leave that in.
    agent["system"] = systemPrompt().empty()
                          ? std::string("You are a helpful assistant.")
                          : systemPrompt();
    rules.push(rule("*", "deny"));
  } else {
    rules.push(rule("shell", "ask"));
    rules.push(rule("edit", "ask"));
    // Without it the tools of MCP servers are offered as they are, rather than
    // to be called from a script; so are OpenCode's own for sessions, one of
    // which would run under other rules, as a subagent would.
    rules.push(rule("execute", "deny"));
    rules.push(rule("opencode_*", "deny"));
    rules.push(rule("subagent", "deny"));
    rules.push(rule("question", "deny"));
    if (!systemPrompt().empty()) {
      if (_instructionsPath.empty())
        _instructionsPath = (fs::temp_directory_path() /
                             ("phantom-opencode-" + PhRandom::randId() + ".md"))
                                .string();
      std::ofstream file(_instructionsPath);
      file << systemPrompt();
      file.close();
      if (!file)
        throw std::runtime_error("cannot write " + _instructionsPath);
      config["instructions"] = Json::array({_instructionsPath});
    }
  }
  rules.push(rule(enginePrefix() + "*", "allow"));
  agent["permissions"] = std::move(rules);
  config["agents"] = Json::object({{kAgentName, std::move(agent)}});
  return config;
}

// OpenCode lists a server's tools once, when it connects.
std::string PhOpenCodeAgent::toolsAtLaunch() const {
  std::string signature = tools().catalog ? "catalog" : "own";
  for (const auto &tool : tools().own)
    signature += "," + tool.name;
  return signature;
}

void PhOpenCodeAgent::setOption(const std::string &id,
                                const std::string &value) {
  request("session/set_config_option",
          Json::object(
              {{"sessionId", _sessionId}, {"configId", id}, {"value", value}}));
}

// Nobody would find a completion's session again. One that cannot be deleted
// is only left behind.
void PhOpenCodeAgent::deleteSession() {
  if (_attached && processRunning())
    try {
      request("session/delete", Json::object({{"sessionId", _sessionId}}));
    } catch (const std::exception &) {
    }
  _sessionId.clear();
  _attached = false;
}

void PhOpenCodeAgent::ensureSession(const EventCallback &emit) {
  const std::string launch = toolsAtLaunch() + "\n" +
                             (replacesBuiltInAgent() ? "own\n" : "coding\n") +
                             systemPrompt();
  if (!_attached || !processRunning() || launch != _launched)
    detach();
  if (reachesEngine()) {
    if (!prepareMcp())
      throw std::runtime_error("failed to start MCP HTTP server for OpenCode");
    registerMcpAgent({}, approvingToolCalls(emit));
  }
  if (!_attached) {
    std::vector<PhProcess::EnvVar> env{
        {"OPENCODE_CONFIG_CONTENT", configuration().toJson()}};
    // Somebody else must not read what the user tells their assistant.
    if (replacesBuiltInAgent())
      env.emplace_back("OPENCODE_DISABLE_CLAUDE_CODE_PROMPT", "1");
    if (!startProcess({"acp"}, env))
      throw std::runtime_error("failed to start OpenCode (is `" + program() +
                               "` installed?)");
    _launched = launch;
    request(
        "initialize",
        Json::object({{"protocolVersion", 1},
                      {"clientCapabilities", Json::object()},
                      {"clientInfo", Json::object({{"name", "PhantomStudio"},
                                                   {"version", "0"}})}}));

    // The server goes in the session, not the configuration: that is in the
    // environment, where every command OpenCode runs could read its token.
    Json servers = Json::array();
    if (reachesEngine()) {
      Json headers = Json::array();
      const Json values = mcpHeaders();
      for (const auto &[name, value] : values.members())
        headers.push(Json::object({{"name", name}, {"value", value}}));
      servers.push(Json::object({{"type", "http"},
                                 {"name", kMcpServerName},
                                 {"url", mcpUrl()},
                                 {"headers", std::move(headers)}}));
    }
    std::error_code ec;
    fs::path directory = launchDirectory();
    if (directory.empty())
      directory = fs::current_path(ec);
    Json params = Json::object({{"cwd", fs::absolute(directory, ec).string()},
                                {"mcpServers", std::move(servers)}});
    Json session;
    if (_sessionId.empty()) {
      session = request("session/new", params);
      _sessionId = session.value("sessionId", std::string());
    } else {
      params["sessionId"] = _sessionId;
      try {
        session = request("session/resume", params);
      } catch (const std::exception &error) {
        if (std::string(error.what()).find("session not found") ==
            std::string::npos)
          throw;
        _sessionId.clear();
        throw std::runtime_error("OpenCode no longer has this conversation; "
                                 "the next message starts a new one.");
      }
    }
    _sessionModel.clear();
    // Its rules are what makes OpenCode ask, so a managed configuration that
    // names another agent must not win.
    for (const auto &option :
         std::as_const(session)["configOptions"].elements())
      if (option.value("id", std::string()) == "mode" &&
          option.value("currentValue", std::string()) != kAgentName)
        setOption("mode", kAgentName);
    _attached = true;
  }
  if (!model().empty() && model() != _sessionModel) {
    setOption("model", model());
    _sessionModel = model();
  }
}

void PhOpenCodeAgent::runTurn(const PhAgentTurn &turn,
                              const EventCallback &callback) {
  beginTurn();
  const TurnEvents events(callback);
  const auto emit = events.emitter();

  std::unordered_map<std::string, ToolCard> cards;
  const auto show = [&](ToolCard &card) {
    if (std::exchange(card.shown, true))
      return;
    card.event.type = PhAgentEvent::Type::ToolCall;
    emit(card.event);
  };
  const auto cardOf = [&](const Json &call) -> ToolCard & {
    const auto id = call.value("toolCallId", std::string());
    auto &card = cards[id];
    card.event.toolId = id;
    if (card.event.toolName.empty())
      card.event.toolName =
          call.value("name", call.value("title", std::string("tool")));
    if (call["rawInput"].isObject() && !call["rawInput"].empty())
      card.event.toolArgs = call["rawInput"];
    return card;
  };
  // Phantom's own calls are reported as they reach the MCP server.
  const auto isEngines = [](const ToolCard &card) {
    return card.event.toolName.starts_with(enginePrefix());
  };

  int contextTokens = 0;
  Incoming incoming;
  incoming.update = [&](const Json &update) {
    const auto kind = update.value("sessionUpdate", std::string());
    if (kind == "agent_message_chunk") {
      PhAgentEvent delta;
      delta.type = PhAgentEvent::Type::AssistantDelta;
      delta.text = update["content"].value("text", std::string());
      if (!delta.text.empty())
        emit(delta);
    } else if (kind == "usage_update") {
      contextTokens = update.value("used", 0);
    } else if (kind == "tool_call" || kind == "tool_call_update") {
      auto &card = cardOf(update);
      const auto status = update.value("status", std::string());
      // Pending, its input is still being written.
      if (isEngines(card) || card.done || status.empty() || status == "pending")
        return;
      show(card);
      if (status != "completed" && status != "failed")
        return;
      card.done = true;
      card.event.type = PhAgentEvent::Type::ToolResult;
      card.event.toolResult = toolOutput(update);
      card.event.toolError = status == "failed";
      emit(card.event);
    }
  };
  incoming.permission = [&](const Json &call) {
    auto &card = cardOf(call);
    if (isEngines(card))
      return true;
    show(card);
    return !cancelled() &&
           (!approval() || approval()({card.event.toolId, card.event.toolName,
                                       card.event.toolArgs}));
  };

  try {
    ensureSession(emit);

    Json prompt = Json::array({textBlock(
        asMessage(turn.message + phAgentAttachmentsAsText(turn.attachments)))});
    for (const auto &attachment : turn.attachments) {
      if (attachment.kind == PhAgentAttachment::Kind::Image)
        prompt.push(Json::object({{"type", "image"},
                                  {"mimeType", attachment.mimeType},
                                  {"data", attachment.base64}}));
      else if (attachment.kind == PhAgentAttachment::Kind::Document)
        prompt.push(Json::object(
            {{"type", "resource"},
             {"resource", Json::object({{"uri", "file:///" + attachment.name},
                                        {"mimeType", attachment.mimeType},
                                        {"blob", attachment.base64}})}}));
    }
    const Json result = request("session/prompt",
                                Json::object({{"sessionId", _sessionId},
                                              {"prompt", std::move(prompt)}}),
                                incoming);

    if (isCompletion())
      deleteSession();
    if (cancelled()) {
      detach();
      return;
    }
    if (result.value("stopReason", std::string()) == "refusal") {
      emit(PhAgentEvent::error("The model refused to answer"));
      return;
    }
    PhAgentEvent usage;
    usage.type = PhAgentEvent::Type::Usage;
    usage.contextTokens = contextTokens;
    usage.outputTokens = result["usage"].value("outputTokens", 0) +
                         result["usage"].value("thoughtTokens", 0);
    emit(usage);
    // Also when it stopped at a tool the user refused, which has its card.
    PhAgentEvent done;
    done.type = PhAgentEvent::Type::Done;
    emit(done);
  } catch (const std::exception &error) {
    if (isCompletion())
      deleteSession();
    // Whatever state it is in, the next turn resumes in a new process.
    detach();
    if (!cancelled())
      emit(PhAgentEvent::error(error.what()));
  }
}
