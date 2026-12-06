#include "scene/graph/nodes/ai/PhAgentToolNode.hpp"

#include "ai/PhAgentAttachment.hpp"
#include "core/PhImage.hpp"
#include "network/PhReflectionRpc.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ai/PhAgentLinks.hpp"

#include <algorithm>

namespace {
using Json = PhArchive;

constexpr const char *kFixedOutputs[] = {"called", "call", "arguments"};

std::pair<std::string, std::string> splitParameter(const std::string &line) {
  const auto colon = line.find(':');
  auto trim = [](std::string text) {
    const auto begin = text.find_first_not_of(" \t");
    const auto end = text.find_last_not_of(" \t");
    return begin == std::string::npos ? std::string()
                                      : text.substr(begin, end - begin + 1);
  };
  if (colon == std::string::npos)
    return {phAgentKey(trim(line)), {}};
  return {phAgentKey(trim(line.substr(0, colon))),
          trim(line.substr(colon + 1))};
}

// An argument on its port: a number, a flag, text -- anything else as its JSON
// text, which the receiver reads.
PhVariant variantOf(const Json &value) {
  if (value.isBool())
    return PhVariant(value.asBool());
  if (value.isNumber())
    return PhVariant(value.asDouble());
  if (value.isString())
    return PhVariant(value.asString());
  if (value.isNull())
    return PhVariant();
  return PhVariant(value.toJson());
}

bool isWired(const PhGraphNode &node, const PhGraphPort *port) {
  auto *container = node.owningContainer();
  if (!container || !port)
    return false;
  for (auto *connection : container->connectionsForNode(&node))
    if (connection->fromPort() == port)
      return true;
  return false;
}
} // namespace

struct PhAgentToolNode::Impl {
  std::string description;
  std::vector<std::string> parameters;
  double timeout = 30;
  std::shared_ptr<PhAgentToolState> state =
      std::make_shared<PhAgentToolState>();
  uint64_t current = 0; // the call the graph is running
};

PhAgentToolNode::PhAgentToolNode() : _impl(std::make_unique<Impl>()) {
  setName("Agent Tool");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("agent", kPhAgentLinkType);
  addExecOutput("called");
  addOutput("call", kPhAgentCallType);
  addOutput("arguments", "string");
}

PhAgentToolNode::~PhAgentToolNode() = default;

const std::string &PhAgentToolNode::description() const {
  return _impl->description;
}
void PhAgentToolNode::setDescription(const std::string &description) {
  if (_impl->description == description)
    return;
  _impl->description = description;
  notifyPropertyChanged("description");
}

const std::vector<std::string> &PhAgentToolNode::parameters() const {
  return _impl->parameters;
}
void PhAgentToolNode::setParameters(
    const std::vector<std::string> &parameters) {
  if (_impl->parameters == parameters)
    return;
  _impl->parameters = parameters;
  // A parameter that stays keeps its port, and what it is wired to.
  std::vector<std::string> wanted;
  for (const auto &line : parameters)
    if (auto name = splitParameter(line).first; !line.empty())
      wanted.push_back(name);
  for (auto *port : getOutputs()) {
    const std::string &name = port->getName();
    const bool fixed =
        std::find(std::begin(kFixedOutputs), std::end(kFixedOutputs), name) !=
        std::end(kFixedOutputs);
    if (!fixed && std::find(wanted.begin(), wanted.end(), name) == wanted.end())
      removePort(port);
  }
  for (const auto &name : wanted)
    if (!findOutput(name))
      addOutput(name, "any");
  notifyPropertyChanged("parameters");
}

double PhAgentToolNode::timeout() const { return _impl->timeout; }
void PhAgentToolNode::setTimeout(double seconds) {
  seconds = std::max(0.1, seconds);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
}

std::shared_ptr<PhAgentToolState> PhAgentToolNode::state() const {
  return _impl->state;
}

void PhAgentToolNode::onStart() {
  PhGraphNode::onStart();
  _impl->state->restart();
  _impl->current = 0;
}

void PhAgentToolNode::onStop() {
  // An agent waiting on this tool is told now, not when its timeout runs out.
  _impl->state->stop();
  PhGraphNode::onStop();
}

void PhAgentToolNode::syncState() {
  auto &state = *_impl->state;
  std::lock_guard lock(state.mutex);
  state.key = phAgentKey(getName());
  state.description = _impl->description;
  state.timeout = _impl->timeout;
  state.parameters.clear();
  for (const auto &line : _impl->parameters)
    if (!line.empty())
      state.parameters.push_back(splitParameter(line));
}

void PhAgentToolNode::process() {
  syncState();
  auto &state = *_impl->state;
  // One call at a time: the graph has one set of argument ports.
  if (_impl->current != 0 && state.isWaitingFor(_impl->current))
    return;
  const auto call = state.takeWaiting();
  if (!call)
    return;
  _impl->current = call->id;
  for (const auto &[name, about] : state.parameters)
    if (auto *port = findOutput(name))
      port->setValue(call->arguments.has(name)
                         ? variantOf(call->arguments[name])
                         : PhVariant());
  if (auto *arguments = findOutput("arguments"))
    arguments->setValue(PhVariant(call->arguments.toJson()));
  if (auto *port = findOutput("call"))
    port->setValue(PhVariant(std::to_string(call->id)));
  trigger("called");
  // Nothing will answer: the call has done what it does by firing.
  if (!isWired(*this, findOutput("call")))
    state.answer(call->id, Json::object({{"done", true}}));
}

PhAgentToolResultNode::PhAgentToolResultNode() {
  setName("Tool Result");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("return");
  addInput("call", kPhAgentCallType);
  addInput("result", "any");
}

void PhAgentToolResultNode::process() {
  const PhGraphPort *callPort = findInput("call");
  auto *container = owningContainer();
  if (!callPort || !container)
    return;
  PhAgentToolNode *tool = nullptr;
  for (auto *connection : container->connectionsForNode(this))
    if (connection->toPort() == callPort && connection->fromPort())
      tool = dynamic_cast<PhAgentToolNode *>(connection->fromPort()->getNode());
  if (!tool)
    return;
  uint64_t id = 0;
  try {
    id = std::stoull(callPort->value().toString());
  } catch (...) {
    return;
  }

  const PhGraphPort *resultPort = findInput("result");
  const PhVariant result = resultPort ? resultPort->value() : PhVariant();
  Json answer;
  if (auto image = result.getAs<PhImage>()) {
    std::string error;
    if (auto picture = PhAgentAttachment::fromImage(*image, "result", error))
      answer = Json::object(
          {{"content",
            Json::array({Json::object({{"type", "image"},
                                       {"mimeType", picture->mimeType},
                                       {"data", picture->base64}})})}});
    else
      answer = Json::object({{"error", error}});
  } else {
    answer = PhReflectionRpc::toJson(result);
  }
  tool->state()->answer(id, std::move(answer));
}

PH_REGISTRATION {
  PhType<PhAgentToolNode>("AgentToolNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A tool made of graph for an Agent: wire `agent` to an "
                 "Agent's `agent` output, and `call` to the Tool Result that "
                 "answers it.")
      .property(
          "description",
          [](const PhAgentToolNode &n) { return n.description(); },
          [](PhAgentToolNode &n, const std::string &v) { n.setDescription(v); })
      .meta(PhMeta::Description, "What the tool does, for the agent.")
      .property(
          "parameters", [](const PhAgentToolNode &n) { return n.parameters(); },
          [](PhAgentToolNode &n, const std::vector<std::string> &v) {
            n.setParameters(v);
          })
      .meta(PhMeta::Description,
            "One per line: \"name\" or \"name: what it is\". Each comes out "
            "on a port of that name.")
      .property(
          "timeout", [](const PhAgentToolNode &n) { return n.timeout(); },
          [](PhAgentToolNode &n, double v) { n.setTimeout(v); })
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Description,
            "Seconds a call waits for its Tool Result before it fails.");

  PhType<PhAgentToolResultNode>("AgentToolResultNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Answers the Agent Tool wired to `call` with `result` when "
                 "`return` fires.");
}
