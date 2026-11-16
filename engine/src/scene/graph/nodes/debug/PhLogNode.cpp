#include "scene/graph/nodes/debug/PhLogNode.hpp"

#include "core/PhDateTime.hpp"
#include "core/PhLog.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <format>

namespace {
// Object-ref values (vectors, dates) would otherwise stringify as
// "[object @ 0x..]".
std::string valueToString(const PhVariant &v) {
  if (!v.isValid())
    return {};
  if (auto vec3 = v.getAs<PhVector3f>())
    return std::format("({}, {}, {})", vec3->x(), vec3->y(), vec3->z());
  if (auto vec2 = v.getAs<PhVector2f>())
    return std::format("({}, {})", vec2->x(), vec2->y());
  if (auto dt = v.getAs<PhDateTime>())
    return dt->toIso8601();
  return v.toString();
}
} // namespace

struct PhLogNode::Impl {
  PhVariant lastValue;
  std::string lastLogged;
  bool hasLogged = false;
  bool logOnChange = true;
  size_t logCount = 0;
};

PhLogNode::PhLogNode() : _impl(std::make_unique<Impl>()) {
  setName("Log");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("in", "any");
}

PhLogNode::~PhLogNode() = default;

const PhVariant &PhLogNode::lastValue() const { return _impl->lastValue; }
std::string PhLogNode::lastValueString() const {
  return valueToString(_impl->lastValue);
}

bool PhLogNode::logOnChange() const { return _impl->logOnChange; }
void PhLogNode::setLogOnChange(bool enable) {
  if (_impl->logOnChange == enable)
    return;
  _impl->logOnChange = enable;
  notifyPropertyChanged("logOnChange");
}

size_t PhLogNode::logCount() const { return _impl->logCount; }

bool PhLogNode::needsGraphTick() const { return !_impl->logOnChange; }

void PhLogNode::onStart() {
  _impl->hasLogged = false;
  _impl->lastLogged.clear();
  _impl->logCount = 0;
}

void PhLogNode::process() {
  auto ins = getInputs();
  if (ins.empty())
    return;
  const auto value = ins.front()->value();
  if (!value.isValid())
    return;

  const std::string str = valueToString(value);
  if (str.empty())
    return; // nothing has arrived yet / empty payload
  if (_impl->logOnChange && _impl->hasLogged && str == _impl->lastLogged)
    return; // unchanged since the last logged value

  _impl->lastValue = value;
  _impl->lastLogged = str;
  _impl->hasLogged = true;
  ++_impl->logCount;
  PH_LOG_INFO("[Graph] {} = {}", getName(), str);
  notifyPropertyChanged("lastValue");
}

PH_REGISTRATION {
  PhType<PhLogNode>("LogNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Debug")
      .property(
          "logOnChange", [](const PhLogNode &n) { return n.logOnChange(); },
          [](PhLogNode &n, bool v) { n.setLogOnChange(v); })
      .readonly_property("lastValue", &PhLogNode::lastValueString);
}
