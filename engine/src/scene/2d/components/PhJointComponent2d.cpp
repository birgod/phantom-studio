#include "scene/2d/components/PhJointComponent2d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

PhVector2f apply(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

} // namespace

struct PhJointComponent2d::Impl {
  PhJoint2dType type = PhJoint2dType::Revolute;
  PhRef<PhNode2d> connected;
  PhVector2f anchor{0.0f, 0.0f};
  PhVector2f connectedAnchor{0.0f, 0.0f};
  float axisAngle = 0.0f;
  bool collideConnected = false;
  bool enableLimit = false;
  float lower = 0.0f;
  float upper = 0.0f;
  bool enableMotor = false;
  float motorSpeed = 0.0f;
  float maxMotorForce = 0.0f;
  bool enableSpring = false;
  float hertz = 1.0f;
  float dampingRatio = 0.7f;
  float length = 0.0f;
};

PhJointComponent2d::PhJointComponent2d() : _impl(std::make_unique<Impl>()) {}
PhJointComponent2d::~PhJointComponent2d() = default;

#define PH_JOINT_SETTING(Type, Getter, Setter, member, name, ...)              \
  Type PhJointComponent2d::Getter() const { return _impl->member; }            \
  void PhJointComponent2d::Setter(Type value) {                                \
    __VA_ARGS__;                                                               \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    authored(name);                                                            \
  }

PH_JOINT_SETTING(PhJoint2dType, getType, setType, type, "type", )
PH_JOINT_SETTING(float, getAxisAngle, setAxisAngle, axisAngle, "axisAngle", )
PH_JOINT_SETTING(bool, getCollideConnected, setCollideConnected,
                 collideConnected, "collideConnected", )
PH_JOINT_SETTING(bool, getEnableLimit, setEnableLimit, enableLimit,
                 "enableLimit", )
PH_JOINT_SETTING(float, getLower, setLower, lower, "lower", )
PH_JOINT_SETTING(float, getUpper, setUpper, upper, "upper", )
PH_JOINT_SETTING(bool, getEnableMotor, setEnableMotor, enableMotor,
                 "enableMotor", )
PH_JOINT_SETTING(float, getMotorSpeed, setMotorSpeed, motorSpeed,
                 "motorSpeed", )
PH_JOINT_SETTING(float, getMaxMotorForce, setMaxMotorForce, maxMotorForce,
                 "maxMotorForce", value = std::max(value, 0.0f))
PH_JOINT_SETTING(bool, getEnableSpring, setEnableSpring, enableSpring,
                 "enableSpring", )
PH_JOINT_SETTING(float, getHertz, setHertz, hertz, "hertz",
                 value = std::max(value, 0.0f))
PH_JOINT_SETTING(float, getDampingRatio, setDampingRatio, dampingRatio,
                 "dampingRatio", value = std::max(value, 0.0f))
PH_JOINT_SETTING(float, getLength, setLength, length, "length",
                 value = std::max(value, 0.0f))
#undef PH_JOINT_SETTING

PhRef<PhNode2d> PhJointComponent2d::getConnected() const {
  return _impl->connected;
}

void PhJointComponent2d::setConnected(PhRef<PhNode2d> node) {
  if (_impl->connected.getId() == node.getId())
    return;
  _impl->connected = std::move(node);
  authored("connected");
}

PhVector2f PhJointComponent2d::getAnchor() const { return _impl->anchor; }
void PhJointComponent2d::setAnchor(const PhVector2f &anchor) {
  if (_impl->anchor == anchor)
    return;
  _impl->anchor = anchor;
  authored("anchor");
}

PhVector2f PhJointComponent2d::getConnectedAnchor() const {
  return _impl->connectedAnchor;
}
void PhJointComponent2d::setConnectedAnchor(const PhVector2f &anchor) {
  if (_impl->connectedAnchor == anchor)
    return;
  _impl->connectedAnchor = anchor;
  authored("connectedAnchor");
}

void PhJointComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *node = getNode();
  if (!node)
    return;
  const PhVector2f anchor = apply(node->getWorldMatrix(), _impl->anchor);
  const PhColor color(0.3f, 0.75f, 1.0f, context.selected ? 1.0f : 0.7f);
  const float r = 5.0f * context.worldPerPixel;
  std::vector<PhVector3f> ring;
  for (int i = 0; i <= 16; ++i) {
    const float a = 2.0f * std::numbers::pi_v<float> * i / 16.0f;
    ring.emplace_back(anchor.x() + r * std::cos(a),
                      anchor.y() + r * std::sin(a), 0.0f);
  }
  context.batch.addPolyline(ring.data(), ring.size(), 1.5f, color);
  // To what it holds: the connected side's anchor, or its node.
  PhVector2f to = _impl->connectedAnchor;
  if (auto *other = _impl->connected.get())
    to = _impl->type == PhJoint2dType::Distance
             ? apply(other->getWorldMatrix(), _impl->connectedAnchor)
             : worldPositionOf(*other);
  else if (_impl->type != PhJoint2dType::Distance)
    return;
  context.batch.addLine({anchor.x(), anchor.y(), 0.0f}, {to.x(), to.y(), 0.0f},
                        1.0f, color);
}

PH_REGISTRATION {
  PhType<PhJointComponent2d>("JointComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhPhysicsComponent2d>()
      .type_meta(PhMeta::Description,
                 "Joins the body of its node to another body, or to the world")
      .begin_enum<PhJoint2dType>("Joint2dType")
      .value("Revolute", PhJoint2dType::Revolute)
      .value("Prismatic", PhJoint2dType::Prismatic)
      .value("Distance", PhJoint2dType::Distance)
      .value("Weld", PhJoint2dType::Weld)
      .value("Wheel", PhJoint2dType::Wheel)
      .end_enum()
      .property(
          "type",
          [](const PhJointComponent2d &c) {
            return static_cast<int>(c.getType());
          },
          [](PhJointComponent2d &c, int v) {
            c.setType(static_cast<PhJoint2dType>(v));
          })
      .meta(PhMeta::Enum, "Joint2dType")
      .property("connected", &PhJointComponent2d::getConnected,
                &PhJointComponent2d::setConnected)
      .meta(PhMeta::Description,
            "The node whose body it joins to; none is the world")
      .property("anchor", &PhJointComponent2d::getAnchor,
                &PhJointComponent2d::setAnchor)
      .meta(PhMeta::Description, "Where the joint is, in this node's frame")
      .property("connectedAnchor", &PhJointComponent2d::getConnectedAnchor,
                &PhJointComponent2d::setConnectedAnchor)
      .meta(PhMeta::Description,
            "Distance: the other end, in the connected node's frame (the "
            "world's with none)")
      .property("axisAngle", &PhJointComponent2d::getAxisAngle,
                &PhJointComponent2d::setAxisAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Prismatic, Wheel: the axis, degrees from the node's x")
      .property("collideConnected", &PhJointComponent2d::getCollideConnected,
                &PhJointComponent2d::setCollideConnected)
      .property("enableLimit", &PhJointComponent2d::getEnableLimit,
                &PhJointComponent2d::setEnableLimit)
      .property("lower", &PhJointComponent2d::getLower,
                &PhJointComponent2d::setLower)
      .meta(PhMeta::Description,
            "Degrees (Revolute) or world units (Prismatic, Wheel, Distance)")
      .property("upper", &PhJointComponent2d::getUpper,
                &PhJointComponent2d::setUpper)
      .property("enableMotor", &PhJointComponent2d::getEnableMotor,
                &PhJointComponent2d::setEnableMotor)
      .property("motorSpeed", &PhJointComponent2d::getMotorSpeed,
                &PhJointComponent2d::setMotorSpeed)
      .meta(PhMeta::Description, "Degrees or world units per second")
      .property("maxMotorForce", &PhJointComponent2d::getMaxMotorForce,
                &PhJointComponent2d::setMaxMotorForce)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Torque (Revolute, Wheel) or force (Prismatic, Distance)")
      .property("enableSpring", &PhJointComponent2d::getEnableSpring,
                &PhJointComponent2d::setEnableSpring)
      .property("hertz", &PhJointComponent2d::getHertz,
                &PhJointComponent2d::setHertz)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "The spring's stiffness, as its frequency; Weld: zero is rigid")
      .property("dampingRatio", &PhJointComponent2d::getDampingRatio,
                &PhJointComponent2d::setDampingRatio)
      .meta(PhMeta::Min, 0.0)
      .property("length", &PhJointComponent2d::getLength,
                &PhJointComponent2d::setLength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Distance: the rest length; zero is the distance when it starts")
      .meta(PhMeta::EditorVisibleWhen, "type")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhJoint2dType::Distance));
}
