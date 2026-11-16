#include "scene/graph/nodes/ai/PhAgentActionNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace {
using Json = nlohmann::json;

const char *portTypeFor(PhAgentValueType type) {
  switch (type) {
  case PhAgentValueType::Number:
  case PhAgentValueType::Integer:
    return "number";
  case PhAgentValueType::Bool:
    return "bool";
  case PhAgentValueType::Text:
  case PhAgentValueType::Json:
    return "string";
  case PhAgentValueType::Pulse:
    return "any";
  }
  return "any";
}

// The default as written in the panel: JSON when it reads as JSON, else text.
Json parseDefault(const std::string &text) {
  const Json parsed = Json::parse(text, nullptr, false);
  return parsed.is_discarded() ? Json(text) : parsed;
}

double numberOf(const Json &value) {
  if (value.is_number())
    return value.get<double>();
  if (value.is_boolean())
    return value.get<bool>() ? 1.0 : 0.0;
  if (value.is_string()) {
    try {
      return std::stod(value.get<std::string>());
    } catch (...) {
    }
  }
  return 0.0;
}

// What goes on the port. JSON goes out as its text: values travel as strings
// and the receiver reads them.
PhVariant variantOf(PhAgentValueType type, const Json &value) {
  switch (type) {
  case PhAgentValueType::Number:
    return PhVariant(numberOf(value));
  case PhAgentValueType::Integer:
    return PhVariant(static_cast<int64_t>(std::llround(numberOf(value))));
  case PhAgentValueType::Bool:
    if (value.is_string()) {
      const auto text = value.get<std::string>();
      return PhVariant(text == "true" || text == "1");
    }
    return PhVariant(numberOf(value) != 0.0);
  case PhAgentValueType::Text:
    return PhVariant(value.is_string() ? value.get<std::string>()
                                       : value.dump());
  case PhAgentValueType::Json:
    return PhVariant(value.dump());
  case PhAgentValueType::Pulse:
    return PhVariant();
  }
  return PhVariant();
}

double now() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
} // namespace

struct PhAgentActionNode::Impl {
  std::string description;
  PhAgentValueType type = PhAgentValueType::Number;
  std::string defaultValue = "0";
  double hold = 0;
  std::shared_ptr<PhAgentActionState> state =
      std::make_shared<PhAgentActionState>();
  double lastSet = 0;
  bool atDefault = true;
};

PhAgentActionNode::PhAgentActionNode() : _impl(std::make_unique<Impl>()) {
  setName("Action");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("agent", kPhAgentLinkType);
  addOutput("value", portTypeFor(_impl->type));
  addExecOutput("changed");
}

PhAgentActionNode::~PhAgentActionNode() = default;

const std::string &PhAgentActionNode::description() const {
  return _impl->description;
}
void PhAgentActionNode::setDescription(const std::string &description) {
  if (_impl->description == description)
    return;
  _impl->description = description;
  notifyPropertyChanged("description");
}

PhAgentValueType PhAgentActionNode::valueType() const { return _impl->type; }
void PhAgentActionNode::setValueType(PhAgentValueType type) {
  if (_impl->type == type)
    return;
  _impl->type = type;
  // The same port, so what it is wired to stays wired.
  if (auto *value = findOutput("value"))
    value->setDataType(portTypeFor(type));
  notifyPropertyChanged("valueType");
}

const std::string &PhAgentActionNode::defaultValue() const {
  return _impl->defaultValue;
}
void PhAgentActionNode::setDefaultValue(const std::string &value) {
  if (_impl->defaultValue == value)
    return;
  _impl->defaultValue = value;
  notifyPropertyChanged("defaultValue");
}

double PhAgentActionNode::hold() const { return _impl->hold; }
void PhAgentActionNode::setHold(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->hold == seconds)
    return;
  _impl->hold = seconds;
  notifyPropertyChanged("hold");
}

std::shared_ptr<PhAgentActionState> PhAgentActionNode::state() const {
  return _impl->state;
}

void PhAgentActionNode::syncState() {
  std::lock_guard lock(_impl->state->mutex);
  _impl->state->key = phAgentKey(getName());
  _impl->state->description = _impl->description;
  _impl->state->type = _impl->type;
}

void PhAgentActionNode::onStart() {
  PhGraphNode::onStart();
  const Json fallback = parseDefault(_impl->defaultValue);
  {
    std::lock_guard lock(_impl->state->mutex);
    _impl->state->pending.reset();
    _impl->state->resetPending = false;
    _impl->state->current = fallback;
  }
  if (auto *value = findOutput("value"))
    value->setValue(variantOf(_impl->type, fallback));
  _impl->atDefault = true;
  _impl->lastSet = now();
}

void PhAgentActionNode::process() {
  syncState();
  std::optional<Json> next;
  bool reset = false;
  {
    std::lock_guard lock(_impl->state->mutex);
    next = std::move(_impl->state->pending);
    _impl->state->pending.reset();
    reset = std::exchange(_impl->state->resetPending, false);
  }
  const double t = now();
  if (!next && !_impl->atDefault &&
      (reset || (_impl->hold > 0 && t - _impl->lastSet > _impl->hold))) {
    next = parseDefault(_impl->defaultValue);
    _impl->atDefault = true;
  } else if (next) {
    _impl->lastSet = t;
    _impl->atDefault = false;
  } else {
    return;
  }

  if (_impl->type == PhAgentValueType::Pulse) {
    // A pulse is fired by true; the default (going back) fires nothing.
    if (!_impl->atDefault && numberOf(*next) != 0.0)
      trigger("changed");
    return;
  }
  {
    std::lock_guard lock(_impl->state->mutex);
    _impl->state->current = *next;
  }
  if (auto *value = findOutput("value"))
    value->setValue(variantOf(_impl->type, *next));
  trigger("changed");
}

PH_REGISTRATION {
  PhType<PhAgentActionNode>("AgentActionNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A value an Agent sets: wire `agent` to an Agent's `agent` "
                 "output and `value` to what it drives.")
      .begin_enum<PhAgentValueType>("AgentValueType")
      .value("Number", PhAgentValueType::Number)
      .value("Integer", PhAgentValueType::Integer)
      .value("Bool", PhAgentValueType::Bool)
      .value("Text", PhAgentValueType::Text)
      .value("Json", PhAgentValueType::Json)
      .value("Pulse", PhAgentValueType::Pulse)
      .end_enum()
      .property(
          "description",
          [](const PhAgentActionNode &n) { return n.description(); },
          [](PhAgentActionNode &n, const std::string &v) {
            n.setDescription(v);
          })
      .meta(PhMeta::Description,
            "What setting it does, for the agent: units, range, when to.")
      .property(
          "valueType",
          [](const PhAgentActionNode &n) {
            return static_cast<int>(n.valueType());
          },
          [](PhAgentActionNode &n, int v) {
            n.setValueType(static_cast<PhAgentValueType>(v));
          })
      .meta(PhMeta::Enum, "AgentValueType")
      .property(
          "defaultValue",
          [](const PhAgentActionNode &n) { return n.defaultValue(); },
          [](PhAgentActionNode &n, const std::string &v) {
            n.setDefaultValue(v);
          })
      .meta(PhMeta::Description,
            "Put out at start, and when the value goes back (hold, a failed "
            "run).")
      .property(
          "hold", [](const PhAgentActionNode &n) { return n.hold(); },
          [](PhAgentActionNode &n, double v) { n.setHold(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds the value lasts without being set again before it goes "
            "back to the default. 0 keeps it.");
}
