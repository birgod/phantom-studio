#include "graph/nodes/math/PhSpringNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

namespace {

// So near, of the value or of 1, and as slow, is at rest.
constexpr double kArrived = 1e-6;

// A damped spring worked out for any length of time at once, rather than in
// steps that a slow frame makes too long: x'' = -2 z w x' - w^2 x.
class Spring {
public:
  Spring(double frequency, double damping, double seconds)
      : _w(2.0 * std::numbers::pi * frequency), _zw(damping * _w) {
    const double inside = damping * damping - 1.0;
    const double decay = std::exp(-_zw * seconds);
    if (std::abs(inside) < 1e-8) {
      _cos = decay;
      _sin = decay * seconds;
    } else if (inside < 0.0) {
      const double turn = _w * std::sqrt(-inside);
      _cos = decay * std::cos(turn * seconds);
      _sin = decay * std::sin(turn * seconds) / turn;
    } else {
      // The two ways it dies away, each on its own: cosh would overflow.
      const double turn = _w * std::sqrt(inside);
      const double slow = std::exp((turn - _zw) * seconds);
      const double fast = std::exp((-turn - _zw) * seconds);
      _cos = (slow + fast) / 2.0;
      _sin = (slow - fast) / 2.0 / turn;
    }
  }

  // `x` is how far it is from where it hangs, `v` how fast it goes.
  void move(double &x, double &v) const {
    const double x0 = x;
    const double v0 = v;
    x = x0 * _cos + (v0 + _zw * x0) * _sin;
    v = v0 * _cos - (_zw * v0 + _w * _w * x0) * _sin;
  }

  bool isAtRest(double x, double v, double size) const {
    const double near = kArrived * std::max(1.0, std::abs(size));
    return std::abs(x) <= near && std::abs(v) <= near * _w;
  }

private:
  double _w;
  double _zw;
  double _cos;
  double _sin;
};

} // namespace

struct PhSpringNode::Impl {
  double frequency = 2.0;
  double damping = 0.4;

  std::optional<PhNumericValue> current;
  std::vector<double> speed; // of each number of `current`
  bool moving = false;
  // The time `current` has not moved for yet.
  double due = 0.0;
};

PhSpringNode::PhSpringNode() : _impl(std::make_unique<Impl>()) {
  setName("Spring");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "any");
  addOutput("out", "any");
}

PhSpringNode::~PhSpringNode() = default;

double PhSpringNode::frequency() const { return _impl->frequency; }
void PhSpringNode::setFrequency(double hertz) {
  hertz = std::max(0.01, hertz);
  if (_impl->frequency == hertz)
    return;
  _impl->frequency = hertz;
  notifyPropertyChanged("frequency");
}

double PhSpringNode::damping() const { return _impl->damping; }
void PhSpringNode::setDamping(double ratio) {
  ratio = std::max(0.0, ratio);
  if (_impl->damping == ratio)
    return;
  _impl->damping = ratio;
  notifyPropertyChanged("damping");
}

bool PhSpringNode::needsGraphTick() const { return _impl->moving; }

void PhSpringNode::process() {
  Impl &s = *_impl;
  const PhVariant &value = findInput("value")->value();
  const auto target = PhNumericValue::from(value);
  const double seconds = std::exchange(s.due, 0.0);
  s.moving = false;
  if (!target) {
    s.current.reset();
    findOutput("out")->setValue(value);
    return;
  }
  // Not a place to hang: it stays where it is.
  if (!target->isFinite())
    return;

  if (s.current && s.current->isLike(*target)) {
    if (s.current->turnTowards(*target))
      for (double &speed : s.speed)
        speed = -speed;
    const Spring spring(s.frequency, s.damping, seconds);
    for (size_t i = 0; i < target->count(); ++i) {
      const double to = target->numbers[i];
      double away = s.current->numbers[i] - to;
      spring.move(away, s.speed[i]);
      s.current->numbers[i] = to + away;
      if (!spring.isAtRest(away, s.speed[i], to))
        s.moving = true;
    }
  }
  if (!s.moving) {
    s.current = target;
    s.speed.assign(target->count(), 0.0);
  }
  findOutput("out")->setValue(s.current->toVariant());
}

void PhSpringNode::onStart() {
  _impl->current.reset();
  _impl->speed.clear();
  _impl->moving = false;
  _impl->due = 0.0;
}

void PhSpringNode::onUpdate(double deltaTime) {
  // As in Smooth: at rest there is only this step's own time.
  if (!_impl->moving)
    _impl->due = 0.0;
  _impl->due += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhSpringNode>("SpringNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Follows a number, a vector, a colour, a rotation or a set of "
                "channels as if on a spring: past it, and back.")
      .property("frequency", &PhSpringNode::frequency,
                &PhSpringNode::setFrequency)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description,
            "How many times a second it swings: higher is a stiffer spring.")
      .property("damping", &PhSpringNode::damping, &PhSpringNode::setDamping)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How soon it stops swinging. 1: no overshoot. 0: never.");
}
