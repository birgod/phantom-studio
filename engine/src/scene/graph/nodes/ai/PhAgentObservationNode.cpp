#include "scene/graph/nodes/ai/PhAgentObservationNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ai/PhAgentLinks.hpp"

#include <algorithm>
#include <chrono>
#include <limits>

struct PhAgentObservationNode::Impl {
  std::string description;
  PhAgentObservationShown shown = PhAgentObservationShown::EveryRun;
  int maxImageSize = 0;
  bool wakesAgent = true;
  uint64_t seenRevision = std::numeric_limits<uint64_t>::max();
  double changedAt = 0;
  std::shared_ptr<PhAgentObservationState> state =
      std::make_shared<PhAgentObservationState>();
};

PhAgentObservationNode::PhAgentObservationNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Observation");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("agent", kPhAgentLinkType);
  addInput("value", "any");
}

PhAgentObservationNode::~PhAgentObservationNode() = default;

const std::string &PhAgentObservationNode::description() const {
  return _impl->description;
}
void PhAgentObservationNode::setDescription(const std::string &description) {
  if (_impl->description == description)
    return;
  _impl->description = description;
  notifyPropertyChanged("description");
}

PhAgentObservationShown PhAgentObservationNode::shown() const {
  return _impl->shown;
}
void PhAgentObservationNode::setShown(PhAgentObservationShown shown) {
  if (_impl->shown == shown)
    return;
  _impl->shown = shown;
  notifyPropertyChanged("shown");
}

int PhAgentObservationNode::maxImageSize() const { return _impl->maxImageSize; }
void PhAgentObservationNode::setMaxImageSize(int pixels) {
  pixels = std::max(0, pixels);
  if (_impl->maxImageSize == pixels)
    return;
  _impl->maxImageSize = pixels;
  notifyPropertyChanged("maxImageSize");
}

bool PhAgentObservationNode::wakesAgent() const { return _impl->wakesAgent; }
void PhAgentObservationNode::setWakesAgent(bool wakes) {
  if (_impl->wakesAgent == wakes)
    return;
  _impl->wakesAgent = wakes;
  notifyPropertyChanged("wakesAgent");
}

std::shared_ptr<PhAgentObservationState> PhAgentObservationNode::state() const {
  return _impl->state;
}

uint64_t PhAgentObservationNode::revision() const {
  const PhGraphPort *value = findInput("value");
  return value ? value->revision() : 0;
}

void PhAgentObservationNode::process() { syncState(); }

void PhAgentObservationNode::syncState() {
  const PhGraphPort *value = findInput("value");
  if (const uint64_t revision = this->revision();
      revision != _impl->seenRevision) {
    _impl->seenRevision = revision;
    _impl->changedAt = std::chrono::duration<double>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
  }
  std::lock_guard lock(_impl->state->mutex);
  _impl->state->key = phAgentKey(getName());
  _impl->state->description = _impl->description;
  _impl->state->value = value ? value->value() : PhVariant();
  _impl->state->shown = _impl->shown;
  _impl->state->maxImageSize = _impl->maxImageSize;
  _impl->state->changedAt = _impl->changedAt;
}

PH_REGISTRATION {
  PhType<PhAgentObservationNode>("AgentObservationNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A value an Agent sees: wire `agent` to an Agent's `agent` "
                 "output. Shown under the node's name.")
      .begin_enum<PhAgentObservationShown>("AgentObservationShown")
      .value("EveryRun", PhAgentObservationShown::EveryRun)
      .value("OnRequest", PhAgentObservationShown::OnRequest)
      .end_enum()
      .property(
          "description",
          [](const PhAgentObservationNode &n) { return n.description(); },
          [](PhAgentObservationNode &n, const std::string &v) {
            n.setDescription(v);
          })
      .meta(PhMeta::Description,
            "What the value is, for the agent: units, range, what it means.")
      .property(
          "shown",
          [](const PhAgentObservationNode &n) {
            return static_cast<int>(n.shown());
          },
          [](PhAgentObservationNode &n, int v) {
            n.setShown(static_cast<PhAgentObservationShown>(v));
          })
      .meta(PhMeta::Enum, "AgentObservationShown")
      .meta(PhMeta::Description,
            "EveryRun: in every run's message. OnRequest: only named there; "
            "the agent reads it with read_observations when it needs it -- "
            "for a camera next to sensors it reads every run, the picture is "
            "what costs.")
      .property(
          "maxImageSize",
          [](const PhAgentObservationNode &n) { return n.maxImageSize(); },
          [](PhAgentObservationNode &n, int v) { n.setMaxImageSize(v); })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Longest side, in pixels, a picture is sent at; 0: as large as a "
            "model takes (1568). Smaller is cheaper and faster; the picture "
            "on the graph is not changed.")
      .property(
          "wakesAgent",
          [](const PhAgentObservationNode &n) { return n.wakesAgent(); },
          [](PhAgentObservationNode &n, bool v) { n.setWakesAgent(v); })
      .meta(PhMeta::Description,
            "Whether a change of it runs an OnChange agent. Turn it off for a "
            "camera: it changes every frame.");
}
