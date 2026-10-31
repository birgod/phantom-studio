#include "PhOmniBaseNode.hpp"
#include "PhGraphPort.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhTensor.hpp"
#include <Eigen/Dense>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <mutex>
#include <numbers>
#include <vector>

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

// This long between frames and a move is over: its wheels will have stopped
// waiting for their next command.
constexpr std::chrono::milliseconds kMoveStall{500};

// "150, -90, 30" -> radians. What does not read as a number is skipped.
std::vector<float> anglesOf(const std::string &text) {
  std::vector<float> angles;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && (text[i] == ',' || std::isspace(
                                                     static_cast<unsigned char>(
                                                         text[i]))))
      ++i;
    size_t end = i;
    while (end < text.size() && text[end] != ',' &&
           !std::isspace(static_cast<unsigned char>(text[end])))
      ++end;
    float degrees = 0.0f;
    const auto [at, error] =
        std::from_chars(text.data() + i, text.data() + end, degrees);
    if (end > i && error == std::errc() && at == text.data() + end)
      angles.push_back(degrees * kDegree);
    i = end;
  }
  return angles;
}

// Element i of a tensor as a float, whatever its float type; NaN when absent.
float elementOf(const PhTensor &tensor, int64_t i) {
  if (i >= tensor.elementCount())
    return std::nanf("");
  if (const float *f = tensor.floatData())
    return f[i];
  if (const double *d = tensor.doubleData())
    return static_cast<float>(d[i]);
  return std::nanf("");
}

} // namespace

struct PhOmniBaseNode::Impl {
  float wheelRadius = 0.05f;
  float baseRadius = 0.125f;
  std::string wheelAngles = "150, -90, 30";
  std::vector<float> angles = anglesOf(wheelAngles);
  // 3000 steps/s on a 4096-step servo: what LeRobot lets LeKiwi's wheels do.
  float maxWheelSpeed = 3000.0f * 2.0f * std::numbers::pi_v<float> / 4096.0f;
  bool reverseWheels = false;
  bool normalized = false;
  float maxSpeed = 0.25f;
  float maxTurn = 90.0f * kDegree;

  float moveSpeed = 0.1f;
  float moveTurnSpeed = 30.0f * kDegree;
  float maxMoveDistance = 0.5f;
  float maxMoveTurn = 180.0f * kDegree;

  // The move under way: how the base goes, for how much longer. Guarded, as
  // moveBy() comes from whichever thread decided.
  using Clock = std::chrono::steady_clock;
  mutable std::mutex moveMutex;
  bool moving = false;
  Eigen::Vector3f moveTwist = Eigen::Vector3f::Zero();
  double moveLeft = 0.0;
  Clock::time_point moveStepped;

  // Row i: how far wheel i's rim moves for a unit of forward, left and turn.
  Eigen::MatrixXf rims() const {
    Eigen::MatrixXf m(static_cast<Eigen::Index>(angles.size()), 3);
    for (size_t i = 0; i < angles.size(); ++i)
      m.row(static_cast<Eigen::Index>(i)) << std::cos(angles[i]),
          std::sin(angles[i]), baseRadius;
    return reverseWheels ? Eigen::MatrixXf(-m) : m;
  }
  Eigen::Vector3f units() const {
    return normalized ? Eigen::Vector3f(maxSpeed, maxSpeed, maxTurn)
                      : Eigen::Vector3f::Ones();
  }
};

PhOmniBaseNode::PhOmniBaseNode() : _impl(std::make_unique<Impl>()) {
  setName("Omni Base");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("forward", "number");
  addInput("left", "number");
  addInput("turn", "number");
  addInput("wheelFeedback", "tensor");
  addOutput("wheels", "tensor");
  addOutput("scale", "number");
  addOutput("measuredForward", "number");
  addOutput("measuredLeft", "number");
  addOutput("measuredTurn", "number");
}

PhOmniBaseNode::~PhOmniBaseNode() = default;

float PhOmniBaseNode::wheelRadius() const { return _impl->wheelRadius; }
void PhOmniBaseNode::setWheelRadius(float metres) {
  if (_impl->wheelRadius == metres)
    return;
  _impl->wheelRadius = metres;
  notifyPropertyChanged("wheelRadius");
}

float PhOmniBaseNode::baseRadius() const { return _impl->baseRadius; }
void PhOmniBaseNode::setBaseRadius(float metres) {
  if (_impl->baseRadius == metres)
    return;
  _impl->baseRadius = metres;
  notifyPropertyChanged("baseRadius");
}

const std::string &PhOmniBaseNode::wheelAngles() const {
  return _impl->wheelAngles;
}
void PhOmniBaseNode::setWheelAngles(const std::string &degrees) {
  if (_impl->wheelAngles == degrees)
    return;
  _impl->wheelAngles = degrees;
  _impl->angles = anglesOf(degrees);
  notifyPropertyChanged("wheelAngles");
}

float PhOmniBaseNode::maxWheelSpeed() const { return _impl->maxWheelSpeed; }
void PhOmniBaseNode::setMaxWheelSpeed(float radiansPerSecond) {
  if (_impl->maxWheelSpeed == radiansPerSecond)
    return;
  _impl->maxWheelSpeed = radiansPerSecond;
  notifyPropertyChanged("maxWheelSpeed");
}

bool PhOmniBaseNode::reverseWheels() const { return _impl->reverseWheels; }
void PhOmniBaseNode::setReverseWheels(bool reverse) {
  if (_impl->reverseWheels == reverse)
    return;
  _impl->reverseWheels = reverse;
  notifyPropertyChanged("reverseWheels");
}

bool PhOmniBaseNode::normalized() const { return _impl->normalized; }
void PhOmniBaseNode::setNormalized(bool normalized) {
  if (_impl->normalized == normalized)
    return;
  _impl->normalized = normalized;
  notifyPropertyChanged("normalized");
}

float PhOmniBaseNode::maxSpeed() const { return _impl->maxSpeed; }
void PhOmniBaseNode::setMaxSpeed(float metresPerSecond) {
  if (_impl->maxSpeed == metresPerSecond)
    return;
  _impl->maxSpeed = metresPerSecond;
  notifyPropertyChanged("maxSpeed");
}

float PhOmniBaseNode::maxTurn() const { return _impl->maxTurn; }
void PhOmniBaseNode::setMaxTurn(float radiansPerSecond) {
  if (_impl->maxTurn == radiansPerSecond)
    return;
  _impl->maxTurn = radiansPerSecond;
  notifyPropertyChanged("maxTurn");
}

bool PhOmniBaseNode::moveBy(float forward, float left, float turn) {
  auto &impl = *_impl;
  const float distance = std::hypot(forward, left);
  const float angle = std::abs(turn);
  if (!std::isfinite(distance) || !std::isfinite(angle) ||
      distance > impl.maxMoveDistance || angle > impl.maxMoveTurn) {
    PH_LOG_WARN("Omni Base: move of {} m and {} rad refused: past the limit of "
                "{} m and {} rad",
                distance, angle, impl.maxMoveDistance, impl.maxMoveTurn);
    return false;
  }
  const float speed = std::min(impl.moveSpeed, impl.maxSpeed);
  const float turnSpeed = std::min(impl.moveTurnSpeed, impl.maxTurn);
  if ((distance > 0.0f && speed <= 0.0f) || (angle > 0.0f && turnSpeed <= 0.0f))
    return false;
  const float seconds = std::max(distance > 0.0f ? distance / speed : 0.0f,
                                 angle > 0.0f ? angle / turnSpeed : 0.0f);
  std::lock_guard lock(impl.moveMutex);
  impl.moving = seconds > 0.0f;
  impl.moveLeft = seconds;
  if (impl.moving)
    impl.moveTwist = Eigen::Vector3f(forward, left, turn) / seconds;
  impl.moveStepped = Impl::Clock::now();
  return true;
}

void PhOmniBaseNode::stopMove() {
  std::lock_guard lock(_impl->moveMutex);
  _impl->moving = false;
}

bool PhOmniBaseNode::moving() const {
  std::lock_guard lock(_impl->moveMutex);
  return _impl->moving;
}

float PhOmniBaseNode::moveSpeed() const { return _impl->moveSpeed; }
void PhOmniBaseNode::setMoveSpeed(float metresPerSecond) {
  if (_impl->moveSpeed == metresPerSecond)
    return;
  _impl->moveSpeed = metresPerSecond;
  notifyPropertyChanged("moveSpeed");
}

float PhOmniBaseNode::moveTurnSpeed() const { return _impl->moveTurnSpeed; }
void PhOmniBaseNode::setMoveTurnSpeed(float radiansPerSecond) {
  if (_impl->moveTurnSpeed == radiansPerSecond)
    return;
  _impl->moveTurnSpeed = radiansPerSecond;
  notifyPropertyChanged("moveTurnSpeed");
}

float PhOmniBaseNode::maxMoveDistance() const { return _impl->maxMoveDistance; }
void PhOmniBaseNode::setMaxMoveDistance(float metres) {
  if (_impl->maxMoveDistance == metres)
    return;
  _impl->maxMoveDistance = metres;
  notifyPropertyChanged("maxMoveDistance");
}

float PhOmniBaseNode::maxMoveTurn() const { return _impl->maxMoveTurn; }
void PhOmniBaseNode::setMaxMoveTurn(float radians) {
  if (_impl->maxMoveTurn == radians)
    return;
  _impl->maxMoveTurn = radians;
  notifyPropertyChanged("maxMoveTurn");
}

void PhOmniBaseNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const auto n = static_cast<int64_t>(_impl->angles.size());
  if (outs.size() < 5 || ins.size() < 4)
    return;
  if (n == 0 || _impl->wheelRadius <= 0.0f) {
    for (auto &out : outs)
      out->setValue(PhVariant());
    return;
  }

  const Eigen::MatrixXf rims = _impl->rims();
  const Eigen::Vector3f units = _impl->units();
  const Eigen::Vector3f twist(static_cast<float>(ins[0]->value().toReal()),
                              static_cast<float>(ins[1]->value().toReal()),
                              static_cast<float>(ins[2]->value().toReal()));
  Eigen::Vector3f wanted = twist.cwiseProduct(units);
  std::unique_lock moveLock(_impl->moveMutex);
  if (_impl->moving && (wanted != Eigen::Vector3f::Zero() || // a hand on the stick
                        Impl::Clock::now() - _impl->moveStepped > kMoveStall))
    _impl->moving = false;
  const bool moving = _impl->moving;
  if (moving)
    wanted = _impl->moveTwist;
  moveLock.unlock();

  Eigen::VectorXf wheels = rims * wanted / _impl->wheelRadius;
  const float fastest = wheels.cwiseAbs().maxCoeff();
  float scale = 1.0f;
  if (_impl->maxWheelSpeed > 0.0f && fastest > _impl->maxWheelSpeed) {
    scale = _impl->maxWheelSpeed / fastest;
    wheels *= scale;
  }
  if (moving) {
    // Slowed by the wheels' limit, it takes as much longer to go as far.
    moveLock.lock();
    const auto now = Impl::Clock::now();
    _impl->moveLeft -=
        std::chrono::duration<double>(now - _impl->moveStepped).count() * scale;
    _impl->moveStepped = now;
    if (_impl->moveLeft <= 0.0)
      _impl->moving = false;
    moveLock.unlock();
  }
  auto out = PhTensor::zeros({n});
  for (int64_t i = 0; i < n; ++i)
    out->floatData()[i] = wheels[static_cast<Eigen::Index>(i)];
  outs[0]->setValue(PhVariant(out));
  outs[1]->setValue(static_cast<double>(scale));

  // Back from what the wheels did: the twist that best explains it (exactly,
  // with three wheels).
  Eigen::Vector3f measured = Eigen::Vector3f::Zero();
  const auto feedback = ins[3]->value().getAs<PhTensor>();
  if (feedback && feedback->isValid() && feedback->elementCount() >= n) {
    Eigen::VectorXf rimSpeeds(static_cast<Eigen::Index>(n));
    bool known = true;
    for (int64_t i = 0; i < n; ++i) {
      const float speed = elementOf(*feedback, i);
      known = known && !std::isnan(speed);
      rimSpeeds[static_cast<Eigen::Index>(i)] = speed * _impl->wheelRadius;
    }
    if (known)
      measured = rims.colPivHouseholderQr().solve(rimSpeeds).cwiseQuotient(
          units);
  }
  outs[2]->setValue(static_cast<double>(measured.x()));
  outs[3]->setValue(static_cast<double>(measured.y()));
  outs[4]->setValue(static_cast<double>(measured.z()));
}

void PhOmniBaseNode::onStop() { stopMove(); }

PH_REGISTRATION {
  PhType<PhOmniBaseNode>("OmniBaseNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Device")
      .property("wheelRadius", &PhOmniBaseNode::wheelRadius,
                &PhOmniBaseNode::setWheelRadius)
      .meta(PhMeta::Description, "The wheels' radius, in metres.")
      .property("baseRadius", &PhOmniBaseNode::baseRadius,
                &PhOmniBaseNode::setBaseRadius)
      .meta(PhMeta::Description,
            "How far each wheel is from the middle of the base, in metres.")
      .property(
          "wheelAngles",
          [](const PhOmniBaseNode &n) { return n.wheelAngles(); },
          [](PhOmniBaseNode &n, const std::string &v) { n.setWheelAngles(v); })
      .meta(PhMeta::Description,
            "One per wheel, in the order of the wheels output: the way each "
            "pushes the base when it turns positively, in degrees from "
            "forward, counterclockwise. LeKiwi's left, back and right are "
            "150, -90, 30.")
      .property("maxWheelSpeed", &PhOmniBaseNode::maxWheelSpeed,
                &PhOmniBaseNode::setMaxWheelSpeed)
      .meta(PhMeta::Description,
            "The fastest a wheel is told to turn, in rad/s: past it, every "
            "wheel slows alike.")
      .property("reverseWheels", &PhOmniBaseNode::reverseWheels,
                &PhOmniBaseNode::setReverseWheels)
      .meta(PhMeta::Description,
            "A wheel turning positively pushes the base the opposite way: for "
            "joints whose axes point out of the base, as LeKiwi's URDF has "
            "them.")
      .property("normalized", &PhOmniBaseNode::normalized,
                &PhOmniBaseNode::setNormalized)
      .meta(PhMeta::Description,
            "Speak [-1, 1], a stick's: 1 is maxSpeed, or maxTurn.")
      .property("maxSpeed", &PhOmniBaseNode::maxSpeed,
                &PhOmniBaseNode::setMaxSpeed)
      .meta(PhMeta::Description, "m/s at 1, normalized.")
      .property("maxTurn", &PhOmniBaseNode::maxTurn,
                &PhOmniBaseNode::setMaxTurn)
      .meta(PhMeta::Description, "rad/s at 1, normalized.")
      .method("moveBy", &PhOmniBaseNode::moveBy)
      .params({"forward", "left", "turn"})
      .meta(PhMeta::Description,
            "One short move, in metres forward and to the left and radians "
            "counterclockwise, then stop. False when past the limits.")
      .method("stopMove", &PhOmniBaseNode::stopMove)
      .readonly_property("moving", &PhOmniBaseNode::moving)
      .meta(PhMeta::Transient, true)
      .property("moveSpeed", &PhOmniBaseNode::moveSpeed,
                &PhOmniBaseNode::setMoveSpeed)
      .meta(PhMeta::Description, "m/s of a moveBy, at most maxSpeed.")
      .property("moveTurnSpeed", &PhOmniBaseNode::moveTurnSpeed,
                &PhOmniBaseNode::setMoveTurnSpeed)
      .meta(PhMeta::Description, "rad/s of a moveBy, at most maxTurn.")
      .property("maxMoveDistance", &PhOmniBaseNode::maxMoveDistance,
                &PhOmniBaseNode::setMaxMoveDistance)
      .meta(PhMeta::Description, "The farthest one moveBy may go, in metres.")
      .property("maxMoveTurn", &PhOmniBaseNode::maxMoveTurn,
                &PhOmniBaseNode::setMaxMoveTurn)
      .meta(PhMeta::Description, "The most one moveBy may turn, in radians.");
}
