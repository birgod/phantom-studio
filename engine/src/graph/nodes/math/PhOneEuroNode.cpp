#include "graph/nodes/math/PhOneEuroNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "math/PhOneEuroFilter.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

struct PhOneEuroNode::Impl {
  float minCutoff = 1.0f;
  float beta = 0.05f;
  std::vector<PhOneEuroFilter> filters; // one for each number
  std::optional<PhNumericValue> before; // what they last gave
  std::optional<std::chrono::steady_clock::time_point> last;
};

PhOneEuroNode::PhOneEuroNode() : _impl(std::make_unique<Impl>()) {
  setName("One Euro");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value");
  addOutput("out");
}

PhOneEuroNode::~PhOneEuroNode() = default;

float PhOneEuroNode::minCutoff() const { return _impl->minCutoff; }

void PhOneEuroNode::setMinCutoff(float hertz) {
  hertz = std::max(hertz, 0.001f);
  if (_impl->minCutoff == hertz)
    return;
  _impl->minCutoff = hertz;
  notifyPropertyChanged("minCutoff");
}

float PhOneEuroNode::beta() const { return _impl->beta; }

void PhOneEuroNode::setBeta(float beta) {
  beta = std::max(beta, 0.0f);
  if (_impl->beta == beta)
    return;
  _impl->beta = beta;
  notifyPropertyChanged("beta");
}

void PhOneEuroNode::onStart() {
  _impl->filters.clear();
  _impl->before.reset();
  _impl->last.reset();
}

void PhOneEuroNode::process() {
  const auto now = std::chrono::steady_clock::now();
  const float dt =
      _impl->last ? std::chrono::duration<float>(now - *_impl->last).count()
                  : 0.0f;
  _impl->last = now;

  const PhVariant &in = findInput("value")->value();
  PhGraphPort &out = *findOutput("out");
  if (!in.isValid()) {
    out.setValue(PhVariant());
    return;
  }
  auto value = PhNumericValue::from(in);
  if (!value) {
    value.emplace();
    value->numbers.front() = in.toReal();
  }
  // Other channels than before are not where those were.
  if (_impl->before && !_impl->before->isLike(*value)) {
    _impl->filters.clear();
    _impl->before.reset();
  }
  if (_impl->before)
    value->turnTowards(*_impl->before);
  _impl->filters.resize(value->count());
  for (size_t i = 0; i < value->count(); ++i)
    value->numbers[i] = _impl->filters[i](static_cast<float>(value->numbers[i]),
                                          dt, _impl->minCutoff, _impl->beta);
  out.setValue(value->toVariant());
  _impl->before = std::move(value);
}

PH_REGISTRATION {
  PhType<PhOneEuroNode>("OneEuroNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Label, "One Euro")
      .typeMeta(PhMeta::Description,
                "Takes the jitter out of a value from a sensor: a number, a "
                "vector, a colour, a rotation or a set of channels.")
      .property("minCutoff", &PhOneEuroNode::minCutoff,
                &PhOneEuroNode::setMinCutoff)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Hertz. Lower is steadier when still and slower to catch up.")
      .property("beta", &PhOneEuroNode::beta, &PhOneEuroNode::setBeta)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much a quick move opens it up. Higher lags less.");
}
