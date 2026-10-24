#include "PhAgentNode.hpp"
#include "PhAgentActionNode.hpp"
#include "PhAgentAttachment.hpp"
#include "PhAgentLinks.hpp"
#include "PhAgentObservationNode.hpp"
#include "PhAgentSession.hpp"
#include "PhAgentToolNode.hpp"
#include "PhGraphAiChoices.hpp"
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
#include <format>
#include <mutex>

namespace {
using Json = nlohmann::json;

double now() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// What the node tells the model before the person's instructions: what it is
// and how it acts. Only what it actually has is mentioned.
std::string systemPromptFor(bool observes, bool acts, bool hasTools,
                            PhAgentToolAccess access) {
  std::string prompt =
      "You are an agent running on your own inside a Phantom Studio node "
      "graph. There is no one to ask, so decide and act.";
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
  if (access != PhAgentToolAccess::None) {
    prompt += " The engine's tools reach the open scenes: find them with "
              "object_call { subsystem: \"SceneServer\", method: "
              "\"getSceneInfos\" } and their objects with getObjectDirectory.";
    if (access == PhAgentToolAccess::ReadOnly)
      prompt += " You may look at the scenes but not edit them.";
  }
  prompt += " End every run with a one-line summary of what you did.";
  return prompt;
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
  std::string provider;
  std::string model;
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
  std::string jobProvider;
  std::string jobModel;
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

  // When it ran, and what it had seen.
  double lastStart = -1;
  std::vector<uint64_t> seenRevisions;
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
  addOutput("agent", kPhAgentLinkType);
  addOutput("response", "string");
  addOutput("error", "string");
  addOutput("busy", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhAgentNode::~PhAgentNode() { _impl->cancelRun(); }

const std::string &PhAgentNode::provider() const { return _impl->provider; }
void PhAgentNode::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  notifyPropertyChanged("provider");
}

const std::string &PhAgentNode::model() const { return _impl->model; }
void PhAgentNode::setModel(const std::string &model) {
  if (_impl->model == model)
    return;
  _impl->model = model;
  notifyPropertyChanged("model");
}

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

std::string PhAgentNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Tools);
}

std::string PhAgentNode::modelChoices() const {
  return phGraphModelChoices(*this, _impl->provider, _impl->model);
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
  _impl->lastStart = t;
  _impl->seenRevisions = revisions;

  // What it sees now, by name. Read straight from the nodes: this is the
  // graph thread, and their states are only filled in when they run.
  const PhGraphPort *promptPort = findInput("prompt");
  std::string text = promptPort ? promptPort->value().toString() : "";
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
    text += (text.empty() ? "" : "\n\n") + std::string("<observations>\n") +
            observed + "</observations>";
  }
  if (text.empty())
    text = "Run.";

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
  _impl->jobProvider = _impl->provider;
  _impl->jobModel = _impl->model;
  _impl->jobSystem =
      systemPromptFor(!links.observations.empty(), !links.actions.empty(),
                      !links.tools.empty(), _impl->toolAccess);
  if (!_impl->instructions.empty())
    _impl->jobSystem += "\n\n" + _impl->instructions;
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

  std::shared_ptr<PhAgentSession> session;
  {
    std::lock_guard lock(_impl->sessionMutex);
    if (!_impl->session || _impl->jobFresh)
      _impl->session = std::make_shared<PhAgentSession>();
    session = _impl->session;
  }
  session->setProvider(_impl->jobProvider);
  session->setModel(_impl->jobModel);
  session->setSystemPrompt(_impl->jobSystem);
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
  PhType<PhAgentNode>("AgentNode")
      .module("SceneGraph")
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
      .end_enum()
      .method("providerChoices", &PhAgentNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhAgentNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "provider", [](const PhAgentNode &n) { return n.provider(); },
          [](PhAgentNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices")
      .property(
          "model", [](const PhAgentNode &n) { return n.model(); },
          [](PhAgentNode &n, const std::string &v) { n.setModel(v); })
      .meta("options_method", "modelChoices")
      .property(
          "instructions", [](const PhAgentNode &n) { return n.instructions(); },
          [](PhAgentNode &n, const std::string &v) { n.setInstructions(v); })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "What it is for and how to go about it. Added to what the node "
            "tells the model about its observations, outputs and tools.")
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
