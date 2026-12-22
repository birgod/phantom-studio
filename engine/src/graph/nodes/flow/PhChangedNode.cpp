#include "graph/nodes/flow/PhChangedNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "math/PhExpression.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {

// The numbers a value is made of; nothing when it is no such value.
std::optional<PhExpressionValue> numbersOf(const PhVariant &value) {
  if (const auto q = value.getAs<PhQuaternionf>()) {
    PhExpressionValue numbers;
    numbers.width = 4;
    numbers.v = {q->x(), q->y(), q->z(), q->w()};
    return numbers;
  }
  return PhExpressionValue::from(value);
}

bool sameNumber(double a, double b, double threshold) {
  if (std::isnan(a) || std::isnan(b))
    return std::isnan(a) && std::isnan(b);
  return a == b || std::abs(a - b) <= threshold;
}

bool sameValue(const PhVariant &a, const PhVariant &b, double threshold) {
  const bool nothingA = !a.isValid() || a.isNull();
  const bool nothingB = !b.isValid() || b.isNull();
  if (nothingA || nothingB)
    return nothingA && nothingB;
  if (a.isString() || b.isString())
    return a.isString() && b.isString() && a.toString() == b.toString();
  const auto x = numbersOf(a);
  const auto y = numbersOf(b);
  if (x && y) {
    if (x->width != y->width)
      return false;
    for (size_t i = 0; i < static_cast<size_t>(x->width); ++i)
      if (!sameNumber(x->v[i], y->v[i], threshold))
        return false;
    return true;
  }
  if (phIsStructured(a) && phIsStructured(b))
    return a.objectRef() == b.objectRef() || phValueJson(a) == phValueJson(b);
  if (a.isObjectRef() && b.isObjectRef())
    return a.objectRef() == b.objectRef();
  return a.isRawRef() && b.isRawRef() && a.rawPtr() == b.rawPtr();
}

} // namespace

struct PhChangedNode::Impl {
  double threshold = 0.0;
  bool first = true; // nothing was read since the start
  PhVariant last;
};

PhChangedNode::PhChangedNode() : _impl(std::make_unique<Impl>()) {
  setName("Changed");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "any");
  addOutput("value", "any");
  addOutput("previous", "any");
  addExecOutput("changed");
}

PhChangedNode::~PhChangedNode() = default;

double PhChangedNode::threshold() const { return _impl->threshold; }
void PhChangedNode::setThreshold(double threshold) {
  threshold = std::max(0.0, threshold);
  if (_impl->threshold == threshold)
    return;
  _impl->threshold = threshold;
  notifyPropertyChanged("threshold");
}

void PhChangedNode::process() {
  const PhVariant &value = findInput("value")->value();
  const bool first = std::exchange(_impl->first, false);
  if (!first && sameValue(value, _impl->last, _impl->threshold))
    return;
  const PhVariant previous = std::exchange(_impl->last, value);
  findOutput("value")->setValue(value);
  findOutput("previous")->setValue(previous);
  if (!first)
    trigger("changed");
}

void PhChangedNode::onStart() {
  _impl->first = true;
  _impl->last = PhVariant();
}

PH_REGISTRATION {
  PhType<PhChangedNode>("ChangedNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Description,
                "Fires each time its value is another one, with the new one "
                "and the one before.")
      .property("threshold", &PhChangedNode::threshold,
                &PhChangedNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far a number, or one of a vector's or a colour's, has to move "
            "from the last one that counted. 0: any change counts.");
}
