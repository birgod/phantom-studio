#include "PhLogNode.hpp"
#include "PhDateTime.hpp"
#include "PhGraphPort.hpp"
#include "PhLogger.hpp"
#include "PhReflection.hpp"
#include "PhVector.hpp"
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
};

PhLogNode::PhLogNode() : _impl(std::make_unique<Impl>()) {
  setName("Log");
  addInput("in", "any");
}

PhLogNode::~PhLogNode() = default;

const PhVariant &PhLogNode::lastValue() const { return _impl->lastValue; }
std::string PhLogNode::lastValueString() const {
  return valueToString(_impl->lastValue);
}

void PhLogNode::process() {
  auto ins = getInputs();
  if (ins.empty())
    return;
  auto value = ins.front()->value();
  if (!value.isValid())
    return;
  _impl->lastValue = value;
  PH_LOG_INFO("[Graph] {} = {}", getName(), valueToString(_impl->lastValue));
  notifyPropertyChanged("lastValue");
}

PH_REGISTRATION {
  PhType<PhLogNode>("PhLogNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .readonly_property("lastValue", &PhLogNode::lastValueString);
}
