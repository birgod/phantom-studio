#include "PhAgentNode.hpp"
#include "PhAgentActionNode.hpp"
#include "PhAgentAttachment.hpp"
#include "PhAgentLinks.hpp"
#include "PhAgentObservationNode.hpp"
#include "PhAgentSession.hpp"
#include "PhAgentToolNode.hpp"
#include "PhChatModelNode.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphContainer.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphTriggerState.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhReflectionRpc.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <format>
#include <mutex>

namespace {
using Json = nlohmann::json;

double now() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// What the model is told: who it is first -- the person's instructions, the
// character it plays -- then how it is run. Only what it actually has is
// mentioned.
std::string systemPromptFor(const std::string &instructions, bool observes,
                            bool acts, bool hasTools,
                            PhAgentToolAccess access) {
  std::string prompt =
      instructions.empty()
          ? "You are an agent running on your own inside a Phantom Studio "
            "node graph."
          : instructions;
  prompt += "\n\nHow you are run: your messages come from a Phantom Studio "
            "node graph, and what you reply is passed on as your response. No "
            "one approves what you do.";
  if (observes)
    prompt += " Each run shows you what you observe now; read_observations "
              "reads it again mid-run.";
  if (acts)
    prompt += " You act through set_outputs: each output drives something in "
              "the graph and takes effect at once. Set only what you mean to "
              "change.";
  if (hasTools)
    prompt += " The other tools you have are pieces of the graph; call them "
              "as their descriptions say.";
  switch (access) {
  case PhAgentToolAccess::None:
    break;
  case PhAgentToolAccess::ReadOnly:
    prompt += " " + PhAgentSession::engineToolsGuide(false) +
              " You may look at the scenes but not change them.";
    break;
  case PhAgentToolAccess::Full:
    prompt += " " + PhAgentSession::engineToolsGuide(true) +
              " You may change the scenes.";
    break;
  }
  return prompt;
}

// The local time, as a person reads it.
std::string localTime() {
  const auto now = std::chrono::system_clock::now();
  try {
    return std::format("{:%Y-%m-%d %H:%M:%S}",
                       std::chrono::current_zone()->to_local(
                           std::chrono::floor<std::chrono::seconds>(now)));
  } catch (const std::exception &) {
    return std::format("{:%Y-%m-%d %H:%M:%S} UTC",
                       std::chrono::floor<std::chrono::seconds>(now));
  }
}

// At most `bytes` of `text`, cut before a character that would not fit whole.
std::string shortened(const std::string &text, size_t bytes) {
  if (text.size() <= bytes)
    return text;
  size_t cut = bytes;
  while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
    --cut;
  return text.substr(0, cut) + "…";
}

// How long ago, as a person says it.
std::string ago(double seconds) {
  if (seconds < 90)
    return std::format("{:.0f} s", seconds);
  if (seconds < 90 * 60)
    return std::format("{:.0f} min", seconds / 60);
  return std::format("{:.1f} h", seconds / 3600);
}

// The observation's value as the agent reads it. A picture travels on its own.
Json observedValue(const PhVariant &value) {
  if (!value.isValid())
    return nullptr;
  return PhReflectionRpc::toJson(value);
}
} // namespace

struct PhAgentNode::Impl {
  // Authoring properties (graph thread).
  std::string instructions;
  PhAgentRunMode mode = PhAgentRunMode::Trigger;
  double interval = 5;
  PhAgentMemory memory = PhAgentMemory::Auto;
  PhAgentToolAccess toolAccess = PhAgentToolAccess::ReadOnly;
  int maxIterations = 8;
  double timeout = 120;
  PhAgentFailureAction onFailure = PhAgentFailureAction::Hold;

  // What the wires give it, collected for each run on the graph thread.
  struct Links {
    std::vector<std::pair<PhAgentObservationNode *,
                          std::shared_ptr<PhAgentObservationState>>>
        observations;
    std::vector<std::shared_ptr<PhAgentActionState>> actions;
    std::vector<std::shared_ptr<PhAgentToolState>> tools;
  };

  // The run's snapshot (graph thread -> worker).
  std::string jobText;
  std::vector<PhAgentAttachment> jobAttachments;
  PhAgentTools jobTools;
  std::shared_ptr<PhChatModel> jobModel;
  std::string jobError; // why there is no model
  std::string jobSystem;
  int jobMaxIterations = 8;
  bool jobFresh = false; // starts a new conversation
  PhAgentToolAccess jobAccess = PhAgentToolAccess::ReadOnly;
  Links jobLinks;

  // The worker's result.
  std::string resultText;
  std::string resultError;

  // Published outputs.
  std::string response;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  // When it ran, and what it had seen and been told.
  double lastStart = -1;
  std::vector<uint64_t> seenRevisions;
  uint64_t seenPrompt = 0;
  std::deque<std::string> unsent; // messages not yet sent, oldest first
  std::string lastSystem;         // of the conversation going on
  // What it said lately, (when, what), for a run that starts afresh.
  std::deque<std::pair<std::string, std::string>> recentReplies;
  PhGraphTriggerState stopTrigger;
  std::atomic<bool> stopRequested{false};
  std::atomic<bool> timedOut{false};

  // Replaced by the worker (a fresh conversation), cancelled by the graph.
  std::mutex sessionMutex;
  std::shared_ptr<PhAgentSession> session;

  void cancelRun() {
    std::shared_ptr<PhAgentSession> running;
    {
      std::lock_guard lock(sessionMutex);
      running = session;
    }
    if (running)
      running->cancel();
    // A tool waiting on the graph is let go at once.
    for (const auto &tool : jobLinks.tools)
      tool->stop();
  }

  // A message is sent once, by whichever run comes next: one that came while
  // it was busy waits for the run after, with any that came after it.
  void notePrompt(const PhGraphPort *port) {
    if (!port || port->revision() == seenPrompt)
      return;
    seenPrompt = port->revision();
    if (std::string text = port->value().toString(); !text.empty())
      unsent.push_back(std::move(text));
    while (unsent.size() > 8)
      unsent.pop_front();
  }

  bool keepsConversation() const {
    switch (memory) {
    case PhAgentMemory::Conversation:
      return true;
    case PhAgentMemory::PerRun:
      return false;
    case PhAgentMemory::Auto:
      return mode == PhAgentRunMode::Trigger;
    }
    return true;
  }
};

PhAgentNode::PhAgentNode() : _impl(std::make_unique<Impl>()) {
  setName("Agent");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger"); // first: the async base watches it
  addExecInput("stop");
  addInput("prompt", "string");
  addInput("model", "chatModel");
  addOutput("agent", kPhAgentLinkType);
  addOutput("response", "string");
  addOutput("error", "string");
  addOutput("busy", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhAgentNode::~PhAgentNode() { _impl->cancelRun(); }

const std::string &PhAgentNode::instructions() const {
  return _impl->instructions;
}
void PhAgentNode::setInstructions(const std::string &instructions) {
  if (_impl->instructions == instructions)
    return;
  _impl->instructions = instructions;
  notifyPropertyChanged("instructions");
}

PhAgentRunMode PhAgentNode::mode() const { return _impl->mode; }
void PhAgentNode::setMode(PhAgentRunMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  notifyPropertyChanged("mode");
}

double PhAgentNode::interval() const { return _impl->interval; }
void PhAgentNode::setInterval(double seconds) {
  seconds = std::max(0.1, seconds);
  if (_impl->interval == seconds)
    return;
  _impl->interval = seconds;
  notifyPropertyChanged("interval");
}

PhAgentMemory PhAgentNode::memory() const { return _impl->memory; }
void PhAgentNode::setMemory(PhAgentMemory memory) {
  if (_impl->memory == memory)
    return;
  _impl->memory = memory;
  notifyPropertyChanged("memory");
}

PhAgentToolAccess PhAgentNode::toolAccess() const { return _impl->toolAccess; }
void PhAgentNode::setToolAccess(PhAgentToolAccess access) {
  if (_impl->toolAccess == access)
    return;
  _impl->toolAccess = access;
  notifyPropertyChanged("toolAccess");
}

int PhAgentNode::maxIterations() const { return _impl->maxIterations; }
void PhAgentNode::setMaxIterations(int maxIterations) {
  maxIterations = std::max(1, maxIterations);
  if (_impl->maxIterations == maxIterations)
    return;
  _impl->maxIterations = maxIterations;
  notifyPropertyChanged("maxIterations");
}

double PhAgentNode::timeout() const { return _impl->timeout; }
void PhAgentNode::setTimeout(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
}

PhAgentFailureAction PhAgentNode::onFailure() const { return _impl->onFailure; }
void PhAgentNode::setOnFailure(PhAgentFailureAction action) {
  if (_impl->onFailure == action)
    return;
  _impl->onFailure = action;
  notifyPropertyChanged("onFailure");
}

bool PhAgentNode::needsGraphTick() const {
  // Interval and OnChange decide for themselves when to run, so they are
  // asked every step.
  return PhAsyncGraphNode::needsGraphTick() ||
         (isStarted() && _impl->mode != PhAgentRunMode::Trigger);
}

void PhAgentNode::onAsyncReset() {
  _impl->response.clear();
  _impl->error.clear();
  _impl->lastStart = -1;
  _impl->seenRevisions.clear();
  _impl->seenPrompt = 0;
  _impl->unsent.clear();
  _impl->lastSystem.clear();
  _impl->recentReplies.clear();
  _impl->stopTrigger.reset();
  std::lock_guard lock(_impl->sessionMutex);
  _impl->session.reset(); // a new play starts a new conversation
}

void PhAgentNode::onStop() {
  _impl->stopRequested.store(true);
  _impl->cancelRun();
  PhAsyncGraphNode::onStop(); // waits for the run
}

bool PhAgentNode::prepareJob() {
  // What is wired to it now.
  Impl::Links links;
  if (auto *container = owningContainer())
    for (auto *connection : container->connectionsForNode(this)) {
      const PhGraphPort *from = connection->fromPort();
      const PhGraphPort *to = connection->toPort();
      if (!from || !to || from->getNode() != this || from->getName() != "agent")
        continue;
      PhGraphNode *node = to->getNode();
      if (auto *observation = dynamic_cast<PhAgentObservationNode *>(node)) {
        observation->syncState();
        links.observations.emplace_back(observation, observation->state());
      } else if (auto *action = dynamic_cast<PhAgentActionNode *>(node)) {
        action->syncState();
        links.actions.push_back(action->state());
      } else if (auto *tool = dynamic_cast<PhAgentToolNode *>(node)) {
        tool->syncState();
        links.tools.push_back(tool->state());
      }
    }

  // Whether it is time: a trigger always is.
  const PhGraphPort *triggerPort = findInput("trigger");
  bool due = detectTrigger(triggerPort ? triggerPort->value() : PhVariant());
  const double t = now();
  const bool rested =
      _impl->lastStart < 0 || t - _impl->lastStart >= _impl->interval;
  std::vector<uint64_t> revisions;
  for (const auto &[node, state] : links.observations)
    revisions.push_back(node->revision());
  switch (_impl->mode) {
  case PhAgentRunMode::Trigger:
    break;
  case PhAgentRunMode::Interval:
    due = due || rested;
    break;
  case PhAgentRunMode::OnChange:
    due = due ||
          (rested && !revisions.empty() && revisions != _impl->seenRevisions);
    break;
  }
  if (!due)
    return false;
  const double since = _impl->lastStart < 0 ? -1 : t - _impl->lastStart;
  _impl->lastStart = t;
  _impl->seenRevisions = revisions;

  // What it sees now, by name. Read straight from the nodes: this is the
  // graph thread, and their states are only filled in when they run.
  // It is told only what is new, whatever started the run: the same words
  // again would read as someone repeating themselves (a timer's tick is not
  // the last thing said, said again).
  _impl->notePrompt(findInput("prompt"));
  std::string said;
  for (const auto &message : _impl->unsent)
    said += (said.empty() ? "" : "\n") + message;
  _impl->unsent.clear();

  // When it is, and -- since nothing else would tell it -- what it said
  // lately when it starts afresh, and that its setup changed when it goes on.
  const bool keeps = _impl->keepsConversation();
  const std::string system = systemPromptFor(
      _impl->instructions, !links.observations.empty(), !links.actions.empty(),
      !links.tools.empty(), _impl->toolAccess);
  std::string context = "Now: " + localTime();
  if (since >= 0)
    context += " (" + ago(since) + " since your last run)";
  if (!keeps && !_impl->recentReplies.empty()) {
    context += "\nYour last replies, oldest first:";
    for (const auto &[when, reply] : _impl->recentReplies)
      context += "\n- [" + when + "] " + reply;
  }
  if (keeps && !_impl->lastSystem.empty() && system != _impl->lastSystem)
    context += "\nYour instructions changed since your last run: do as they "
               "say now, whatever was said before.";
  _impl->lastSystem = keeps ? system : std::string();
  std::string text = "<context>\n" + context + "\n</context>\n\n" +
                     (said.empty() ? std::string("No new message.") : said);
  std::vector<PhAgentAttachment> attachments;
  if (!links.observations.empty()) {
    std::string observed;
    for (const auto &[node, state] : links.observations) {
      const std::string key = phAgentKey(node->getName());
      const PhGraphPort *valuePort = node->findInput("value");
      const PhVariant value = valuePort ? valuePort->value() : PhVariant();
      observed += "- " + key;
      if (!node->description().empty())
        observed += " (" + node->description() + ")";
      if (auto image = value.getAs<PhImage>()) {
        std::string error;
        if (auto picture =
                PhAgentAttachment::fromImage(*image, key + ".jpg", error)) {
          attachments.push_back(std::move(*picture));
          observed += ": the attached picture " + key + ".jpg\n";
        } else {
          observed += ": no picture (" + error + ")\n";
        }
      } else {
        observed += ": " + observedValue(value).dump() + "\n";
      }
    }
    text += "\n\n<observations>\n" + observed + "</observations>";
  }

  // What it can call: the wired pieces, and the engine's tools as allowed.
  PhAgentTools tools;
  tools.catalog = _impl->toolAccess != PhAgentToolAccess::None;
  if (!links.observations.empty()) {
    std::vector<std::shared_ptr<PhAgentObservationState>> states;
    for (const auto &[node, state] : links.observations)
      states.push_back(state);
    PhToolCatalog::Tool read;
    read.name = "read_observations";
    read.description = "What you observe now, by name; pictures as images.";
    read.inputSchema = {{"type", "object"}, {"properties", Json::object()}};
    read.readOnly = true;
    read.handler = [states](const Json &) {
      Json values = Json::object();
      Json content = Json::array();
      for (const auto &state : states) {
        std::lock_guard lock(state->mutex);
        if (auto image = state->value.getAs<PhImage>()) {
          std::string error;
          if (auto picture = PhAgentAttachment::fromImage(
                  *image, state->key + ".jpg", error)) {
            values[state->key] = "picture " + std::to_string(content.size());
            content.push_back({{"type", "image"},
                               {"mimeType", picture->mimeType},
                               {"data", picture->base64}});
            continue;
          }
        }
        values[state->key] = observedValue(state->value);
      }
      content.insert(content.begin(),
                     {{"type", "text"}, {"text", values.dump()}});
      return Json{{"content", content}};
    };
    tools.own.push_back(std::move(read));
  }
  if (!links.actions.empty()) {
    Json properties = Json::object();
    for (const auto &state : links.actions) {
      std::lock_guard lock(state->mutex);
      Json schema = phAgentValueSchema(state->type);
      std::string about = state->description;
      if (!state->current.is_null())
        about += (about.empty() ? "" : " ") + std::string("Now: ") +
                 state->current.dump() + ".";
      if (!about.empty())
        schema["description"] = about;
      properties[state->key] = std::move(schema);
    }
    PhToolCatalog::Tool set;
    set.name = "set_outputs";
    set.description = "Set your outputs, by name. Each takes effect at once.";
    set.inputSchema = {{"type", "object"},
                       {"properties", std::move(properties)},
                       {"additionalProperties", false}};
    set.readOnly = true; // its own outputs: nothing to ask about
    set.handler = [actions = links.actions](const Json &args) {
      Json done = Json::array();
      Json unknown = Json::array();
      for (const auto &[key, value] : args.items()) {
        bool found = false;
        for (const auto &state : actions) {
          std::lock_guard lock(state->mutex);
          if (state->key != key)
            continue;
          state->pending = value;
          found = true;
          break;
        }
        (found ? done : unknown).push_back(key);
      }
      if (done.empty() && !unknown.empty())
        throw std::runtime_error("no such output: " + unknown.dump());
      Json result = {{"set", done}};
      if (!unknown.empty())
        result["unknown"] = unknown;
      return result;
    };
    tools.own.push_back(std::move(set));
  }
  for (const auto &state : links.tools) {
    state->restart(); // a stop that let a call go is over
    std::lock_guard lock(state->mutex);
    Json properties = Json::object();
    for (const auto &[name, about] : state->parameters)
      properties[name] =
          about.empty() ? Json::object() : Json{{"description", about}};
    PhToolCatalog::Tool tool;
    tool.name = state->key;
    tool.description = state->description;
    tool.inputSchema = {{"type", "object"}, {"properties", properties}};
    tool.readOnly = true; // wired in by the person who built the graph
    tool.handler = [state](const Json &args) { return state->call(args); };
    tools.own.push_back(std::move(tool));
  }

  _impl->jobText = std::move(text);
  _impl->jobAttachments = std::move(attachments);
  _impl->jobTools = std::move(tools);
  _impl->jobModel = phTakeChatModel(*this, _impl->jobError);
  if (_impl->jobModel && !_impl->jobModel->supportsTools()) {
    _impl->jobError = _impl->jobModel->displayName() + " cannot use tools";
    _impl->jobModel.reset();
  }
  _impl->jobSystem = system;
  _impl->jobMaxIterations = _impl->maxIterations;
  _impl->jobFresh = !_impl->keepsConversation();
  _impl->jobAccess = _impl->toolAccess;
  _impl->jobLinks = std::move(links);
  _impl->stopRequested.store(false);
  _impl->timedOut.store(false);
  return true;
}

void PhAgentNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();

  std::shared_ptr<PhChatModel> model = std::move(_impl->jobModel);
  if (!model) {
    _impl->resultError = _impl->jobError;
    return;
  }

  std::shared_ptr<PhAgentSession> session;
  {
    std::lock_guard lock(_impl->sessionMutex);
    if (!_impl->session || _impl->jobFresh)
      _impl->session = std::make_shared<PhAgentSession>();
    session = _impl->session;
  }
  session->setChatModel(std::move(model));
  session->setSystemPrompt(_impl->jobSystem);
  // It is whoever the instructions say, not a CLI's coding assistant.
  session->setReplacesBuiltInAgent(true);
  session->setMaxIterations(_impl->jobMaxIterations);
  session->setTools(_impl->jobTools);
  // There is no one to ask: what the access allows runs, the rest is refused.
  if (_impl->jobAccess == PhAgentToolAccess::Full)
    session->setApprovalCallback({});
  else
    session->setApprovalCallback([](const PhAgentToolUse &) { return false; });
  if (_impl->stopRequested.load())
    return;

  session->send(_impl->jobText, nullptr, _impl->jobAttachments,
                [&](size_t, const PhAgentEntry &entry) {
                  if (entry.kind == PhAgentEntry::Kind::Assistant)
                    _impl->resultText = entry.text;
                  else if (entry.kind == PhAgentEntry::Kind::Error)
                    _impl->resultError = entry.text;
                });
}

void PhAgentNode::publishResult() {
  if (_impl->timedOut.load())
    _impl->resultError = std::format("timed out after {:g}s", _impl->timeout);
  else if (_impl->stopRequested.load() && _impl->resultError.empty())
    _impl->resultError = "stopped";
  _impl->response = _impl->resultText;
  _impl->error = _impl->resultError;
  if (_impl->error.empty() && !_impl->response.empty()) {
    _impl->recentReplies.emplace_back(localTime(),
                                      shortened(_impl->response, 400));
    while (_impl->recentReplies.size() > 3)
      _impl->recentReplies.pop_front();
  }
  ++_impl->donePulse;
  if (_impl->error.empty())
    return;
  ++_impl->failedPulse;
  if (_impl->onFailure == PhAgentFailureAction::Reset)
    for (const auto &action : _impl->jobLinks.actions) {
      std::lock_guard lock(action->mutex);
      action->pending.reset();
      action->resetPending = true;
    }
}

void PhAgentNode::onProcessTick() {
  _impl->notePrompt(findInput("prompt"));
  const PhGraphPort *stopPort = findInput("stop");
  if (_impl->stopTrigger.detect(stopPort ? stopPort->value() : PhVariant()) &&
      running()) {
    _impl->stopRequested.store(true);
    _impl->cancelRun();
  }
  if (running() && _impl->timeout > 0 && !_impl->timedOut.load() &&
      now() - _impl->lastStart > _impl->timeout) {
    _impl->timedOut.store(true);
    _impl->cancelRun();
  }

  if (auto *agent = findOutput("agent"))
    agent->setValue(PhVariant(getId()));
  if (auto *response = findOutput("response"))
    response->setValue(PhVariant(_impl->response));
  if (auto *error = findOutput("error"))
    error->setValue(PhVariant(_impl->error));
  if (auto *busy = findOutput("busy"))
    busy->setValue(PhVariant(running()));
  if (auto *done = findOutput("done"); done && _impl->donePulse > 0)
    done->setValue(_impl->donePulse);
  if (auto *failed = findOutput("failed"); failed && _impl->failedPulse > 0)
    failed->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhAgentNode> type("AgentNode");
  type.module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "An agent that runs on its own: wire Observations, Actions "
                 "and Agent Tools to `agent`.")
      .begin_enum<PhAgentRunMode>("AgentRunMode")
      .value("Trigger", PhAgentRunMode::Trigger)
      .value("Interval", PhAgentRunMode::Interval)
      .value("OnChange", PhAgentRunMode::OnChange)
      .end_enum()
      .begin_enum<PhAgentMemory>("AgentMemory")
      .value("Auto", PhAgentMemory::Auto)
      .value("Conversation", PhAgentMemory::Conversation)
      .value("PerRun", PhAgentMemory::PerRun)
      .end_enum()
      .begin_enum<PhAgentToolAccess>("AgentToolAccess")
      .value("None", PhAgentToolAccess::None)
      .value("ReadOnly", PhAgentToolAccess::ReadOnly)
      .value("Full", PhAgentToolAccess::Full)
      .end_enum()
      .begin_enum<PhAgentFailureAction>("AgentFailureAction")
      .value("Hold", PhAgentFailureAction::Hold)
      .value("Reset", PhAgentFailureAction::Reset)
      .end_enum();
  type.property(
          "instructions", [](const PhAgentNode &n) { return n.instructions(); },
          [](PhAgentNode &n, const std::string &v) { n.setInstructions(v); })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "Who it is and what it is for -- a character to play, a job to "
            "do. It comes first; what the node adds after it only says how "
            "it is run (its observations, outputs and tools).")
      .property(
          "mode",
          [](const PhAgentNode &n) { return static_cast<int>(n.mode()); },
          [](PhAgentNode &n, int v) {
            n.setMode(static_cast<PhAgentRunMode>(v));
          })
      .meta(PhMeta::Enum, "AgentRunMode")
      .meta(PhMeta::Description,
            "Trigger: when `trigger` fires. Interval: every `interval` "
            "seconds. OnChange: when an observation changes, at most every "
            "`interval` seconds. `trigger` runs it in every mode.")
      .property(
          "interval", [](const PhAgentNode &n) { return n.interval(); },
          [](PhAgentNode &n, double v) { n.setInterval(v); })
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Description,
            "Seconds between runs (Interval), or the least between them "
            "(OnChange).")
      .property(
          "memory",
          [](const PhAgentNode &n) { return static_cast<int>(n.memory()); },
          [](PhAgentNode &n, int v) {
            n.setMemory(static_cast<PhAgentMemory>(v));
          })
      .meta(PhMeta::Enum, "AgentMemory")
      .meta(PhMeta::Description,
            "Whether a run continues the conversation of the one before. "
            "Auto: Trigger does, Interval and OnChange start afresh so a loop "
            "does not grow without end.")
      .property(
          "toolAccess",
          [](const PhAgentNode &n) { return static_cast<int>(n.toolAccess()); },
          [](PhAgentNode &n, int v) {
            n.setToolAccess(static_cast<PhAgentToolAccess>(v));
          })
      .meta(PhMeta::Enum, "AgentToolAccess")
      .meta(PhMeta::Description,
            "What it may do with the engine's tools. None: only what is "
            "wired to it. ReadOnly: also look at the scenes. Full: also edit "
            "them (undoable). There is no one to ask in a graph.")
      .property(
          "maxIterations",
          [](const PhAgentNode &n) { return n.maxIterations(); },
          [](PhAgentNode &n, int v) { n.setMaxIterations(v); })
      .meta(PhMeta::Min, 1)
      .property(
          "timeout", [](const PhAgentNode &n) { return n.timeout(); },
          [](PhAgentNode &n, double v) { n.setTimeout(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds a run may take before it is stopped and fails. 0: no "
            "limit.")
      .property(
          "onFailure",
          [](const PhAgentNode &n) { return static_cast<int>(n.onFailure()); },
          [](PhAgentNode &n, int v) {
            n.setOnFailure(static_cast<PhAgentFailureAction>(v));
          })
      .meta(PhMeta::Enum, "AgentFailureAction")
      .meta(PhMeta::Description,
            "When a run fails or is stopped: Hold keeps the actions as they "
            "are, Reset puts them back to their defaults.");
}
