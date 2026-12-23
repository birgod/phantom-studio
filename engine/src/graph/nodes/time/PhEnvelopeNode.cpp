#include "graph/nodes/time/PhEnvelopeNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

// What is left of the way after a part of the time it takes, as in Signal
// Envelope: a curve that is all but there at the end of it.
double left(double seconds, double time) {
  if (seconds <= 0.0)
    return 1.0;
  return time > 0.0 ? std::exp(-5.0 * seconds / time) : 0.0;
}

constexpr double kArrived = 1e-5;

} // namespace

struct PhEnvelopeNode::Impl {
  double attack = 0.01;
  double decay = 0.1;
  double sustain = 0.7;
  double release = 0.3;
  bool held = false;

  enum class Stage { Away, Attack, Hold };
  struct Shape {
    Stage stage = Stage::Away;
    bool open = false;
    bool struck = false; // by a trigger: away once it is up
    double level = 0.0;
  };
  std::vector<Shape> shapes; // of each channel
  // The time they have not moved for yet.
  double due = 0.0;
  uint64_t seenTrigger = 0;

  // However long that is: what is left of it after one stage is the next's.
  void move(Shape &shape, double seconds) const {
    if (shape.stage == Stage::Attack) {
      const double up = (1.0 - shape.level) * attack;
      if (seconds < up) {
        shape.level += seconds / attack;
        return;
      }
      seconds -= up;
      shape.level = 1.0;
      shape.stage = shape.open ? Stage::Hold : Stage::Away;
      shape.struck = false;
    }
    const double to = shape.stage == Stage::Hold ? sustain : 0.0;
    shape.level =
        to + (shape.level - to) *
                 left(seconds, shape.stage == Stage::Hold ? decay : release);
    if (std::abs(shape.level - to) < kArrived)
      shape.level = to;
  }

  bool moves(const Shape &shape) const {
    return shape.stage == Stage::Attack ||
           shape.level != (shape.stage == Stage::Hold ? sustain : 0.0);
  }
};

PhEnvelopeNode::PhEnvelopeNode() : _impl(std::make_unique<Impl>()) {
  setName("Envelope");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addInput("gate", "any");
  addOutput("out", "channels");
}

PhEnvelopeNode::~PhEnvelopeNode() = default;

double PhEnvelopeNode::attack() const { return _impl->attack; }
void PhEnvelopeNode::setAttack(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->attack == seconds)
    return;
  _impl->attack = seconds;
  notifyPropertyChanged("attack");
}

double PhEnvelopeNode::decay() const { return _impl->decay; }
void PhEnvelopeNode::setDecay(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->decay == seconds)
    return;
  _impl->decay = seconds;
  notifyPropertyChanged("decay");
}

double PhEnvelopeNode::sustain() const { return _impl->sustain; }
void PhEnvelopeNode::setSustain(double level) {
  level = std::clamp(level, 0.0, 1.0);
  if (_impl->sustain == level)
    return;
  _impl->sustain = level;
  notifyPropertyChanged("sustain");
}

double PhEnvelopeNode::release() const { return _impl->release; }
void PhEnvelopeNode::setRelease(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->release == seconds)
    return;
  _impl->release = seconds;
  notifyPropertyChanged("release");
}

bool PhEnvelopeNode::held() const { return _impl->held; }
void PhEnvelopeNode::setHeld(bool held) {
  if (_impl->held == held)
    return;
  _impl->held = held;
  notifyPropertyChanged("held");
}

bool PhEnvelopeNode::needsGraphTick() const {
  return std::ranges::any_of(_impl->shapes, [this](const Impl::Shape &shape) {
    return _impl->moves(shape);
  });
}

void PhEnvelopeNode::process() {
  Impl &s = *_impl;
  auto gate = PhNumericValue::from(findInput("gate")->value());
  if (!gate)
    gate.emplace();
  // Levels are no colour, and none of them turns.
  if (gate->kind == PhNumericValue::Kind::Color ||
      gate->kind == PhNumericValue::Kind::Rotation)
    gate->kind = PhNumericValue::Kind::Vector;
  s.shapes.resize(gate->count());

  const double seconds = std::exchange(s.due, 0.0);
  const uint64_t trigger = findInput("trigger")->revision();
  const bool struck = std::exchange(s.seenTrigger, trigger) != trigger;
  for (size_t i = 0; i < s.shapes.size(); ++i) {
    Impl::Shape &shape = s.shapes[i];
    s.move(shape, seconds);
    const bool open = s.held || gate->numbers[i] > 0.0;
    if (struck || (open && !shape.open)) {
      shape.stage = Impl::Stage::Attack;
      shape.struck = struck;
    } else if (!open && !shape.struck) {
      shape.stage = Impl::Stage::Away;
    }
    shape.open = open;
    // With no attack it is up at once, and is seen there.
    s.move(shape, 0.0);
    gate->numbers[i] = shape.level;
  }
  findOutput("out")->setValue(gate->toVariant());
}

void PhEnvelopeNode::onStart() {
  _impl->shapes.clear();
  _impl->due = 0.0;
  _impl->seenTrigger = findInput("trigger")->revision();
}

void PhEnvelopeNode::onUpdate(double deltaTime) {
  _impl->due += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhEnvelopeNode>("EnvelopeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Time")
      .typeMeta(PhMeta::Description,
                "How something comes and goes, 0 to 1. It is held while the "
                "gate is above 0; a pulse at trigger is a flash. Channels at "
                "the gate have one each.")
      .property("attack", &PhEnvelopeNode::attack, &PhEnvelopeNode::setAttack)
      .meta(PhMeta::Description, "How long it takes to rise.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("decay", &PhEnvelopeNode::decay, &PhEnvelopeNode::setDecay)
      .meta(PhMeta::Description, "How long it then takes to fall to sustain.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("sustain", &PhEnvelopeNode::sustain,
                &PhEnvelopeNode::setSustain)
      .meta(PhMeta::Description, "Where it stays while the gate is open.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("release", &PhEnvelopeNode::release,
                &PhEnvelopeNode::setRelease)
      .meta(PhMeta::Description, "How long it takes to fall away afterwards.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("held", &PhEnvelopeNode::held, &PhEnvelopeNode::setHeld)
      .meta(PhMeta::Description, "Opens the gate for as long as it is on.");
}
