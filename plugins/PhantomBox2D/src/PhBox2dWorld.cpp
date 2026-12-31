#include "PhBox2dWorld.hpp"

#include <core/PhLog.hpp>

#include <algorithm>
#include <cstdint>
#include <numbers>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <box2d/box2d.h>

namespace {

b2Vec2 vec(const PhVector2f &v) { return {v.x(), v.y()}; }
b2Pos pos(const PhVector2f &v) { return {v.x(), v.y()}; }
PhVector2f vec(b2Vec2 v) { return {v.x, v.y}; }
#ifdef BOX2D_DOUBLE_PRECISION
PhVector2f vec(b2Pos v) {
  return {static_cast<float>(v.x), static_cast<float>(v.y)};
}
#endif

b2Vec2 vec2(const PhVector3f &v) { return {v.x(), v.y()}; }

b2Transform frame(const PhPhysics2dFrame &f) {
  return {vec(f.position), b2MakeRot(f.angle)};
}

void *tag(size_t index) {
  return reinterpret_cast<void *>(static_cast<uintptr_t>(index + 1));
}

// The index a user data pointer was made from; npos for none.
size_t untag(void *data) {
  const auto value = reinterpret_cast<uintptr_t>(data);
  return value == 0 ? std::string::npos : static_cast<size_t>(value - 1);
}

b2BodyType bodyType(PhBody2dMotion motion) {
  switch (motion) {
  case PhBody2dMotion::Static:
    return b2_staticBody;
  case PhBody2dMotion::Kinematic:
    return b2_kinematicBody;
  case PhBody2dMotion::Dynamic:
    break;
  }
  return b2_dynamicBody;
}

class PhBox2dWorld final : public PhPhysics2dWorld {
public:
  explicit PhBox2dWorld(const PhPhysics2dWorldDesc &desc) : _desc(desc) {}
  ~PhBox2dWorld() override { destroy(); }

  void rebuild(const PhPhysics2dSnapshot &snapshot) override {
    destroy();
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = vec(_desc.gravity);
    // Hits tell how fast a contact began: all but the slowest.
    def.hitEventThreshold = 0.05f;
    _world = b2CreateWorld(&def);

    // What a joint to the world holds on to.
    b2BodyDef groundDef = b2DefaultBodyDef();
    _ground = b2CreateBody(_world, &groundDef);

    for (const auto &body : snapshot.bodies)
      addBody(body);
    for (const auto &joint : snapshot.joints)
      addJoint(joint);
  }

  void moveKinematic(const std::string &body, const PhVector2f &target,
                     float targetAngle, double dt) override {
    const auto it = _bodies.find(body);
    if (it == _bodies.end() || dt <= 0.0)
      return;
    b2Body_SetTargetTransform(it->second, {pos(target), b2MakeRot(targetAngle)},
                              static_cast<float>(dt), true);
  }

  void push(const PhPhysics2dPush &p) override {
    const auto it = _bodies.find(p.body);
    if (it == _bodies.end())
      return;
    const b2BodyId id = it->second;
    using Kind = PhPhysics2dPush::Kind;
    switch (p.kind) {
    case Kind::Force:
      p.atPoint ? b2Body_ApplyForce(id, vec(p.value), pos(p.point), true)
                : b2Body_ApplyForceToCenter(id, vec(p.value), true);
      break;
    case Kind::Impulse:
      p.atPoint
          ? b2Body_ApplyLinearImpulse(id, vec(p.value), pos(p.point), true)
          : b2Body_ApplyLinearImpulseToCenter(id, vec(p.value), true);
      break;
    case Kind::Torque:
      b2Body_ApplyTorque(id, p.scalar, true);
      break;
    case Kind::AngularImpulse:
      b2Body_ApplyAngularImpulse(id, p.scalar, true);
      break;
    case Kind::LinearVelocity:
      b2Body_SetLinearVelocity(id, vec(p.value));
      b2Body_SetAwake(id, true);
      break;
    case Kind::AngularVelocity:
      b2Body_SetAngularVelocity(id, p.scalar);
      b2Body_SetAwake(id, true);
      break;
    case Kind::Teleport:
      b2Body_SetTransform(id, pos(p.value), b2MakeRot(p.scalar));
      b2Body_SetAwake(id, true);
      break;
    }
  }

  void pull(const std::string &body, const PhPhysicsPull &by,
            double dt) override {
    const auto it = _bodies.find(body);
    if (it == _bodies.end() || b2Body_GetType(it->second) != b2_dynamicBody)
      return;
    const b2BodyId id = it->second;
    const b2Vec2 velocity = b2Body_GetLinearVelocity(id);
    const PhVector3f pulled =
        phPhysicsPulled(by, {velocity.x, velocity.y, 0.0f}, dt);
    const PhVector3f turned = phPhysicsPulled(
        by.turning(), {0.0f, 0.0f, b2Body_GetAngularVelocity(id)}, dt);
    // One that nothing pulls may sleep.
    if (pulled.x() != 0.0f || pulled.y() != 0.0f)
      b2Body_ApplyForceToCenter(id, b2Body_GetMass(id) * vec2(pulled), true);
    if (turned.z() != 0.0f)
      b2Body_ApplyTorque(id, b2Body_GetRotationalInertia(id) * turned.z(),
                         true);
  }

  void step(double dt) override {
    if (!b2World_IsValid(_world) || dt <= 0.0)
      return;
    b2World_Step(_world, static_cast<float>(dt), std::max(1, _desc.subSteps));
    readEvents();
  }

  void writeBack(std::vector<PhPhysics2dBodyState> &out) override {
    for (size_t i = 0; i < _bodyIds.size(); ++i) {
      const b2BodyId id = _bodyIds[i];
      if (!b2Body_IsValid(id) || b2Body_GetType(id) == b2_staticBody)
        continue;
      PhPhysics2dBodyState state;
      state.id = _bodyNames[i];
      state.position = vec(b2Body_GetPosition(id));
      state.angle = b2Rot_GetAngle(b2Body_GetRotation(id));
      state.centerOfMass = vec(b2Body_GetWorldCenter(id));
      state.linearVelocity = vec(b2Body_GetLinearVelocity(id));
      state.angularVelocity = b2Body_GetAngularVelocity(id);
      state.awake = b2Body_IsAwake(id);
      out.push_back(std::move(state));
    }
  }

  std::vector<PhPhysics2dContact> drainContacts() override {
    return std::exchange(_contacts, {});
  }

  PhPhysics2dRayHit raycast(const PhVector2f &origin,
                            const PhVector2f &translation,
                            uint32_t mask) override {
    PhPhysics2dRayHit hit;
    if (!b2World_IsValid(_world))
      return hit;
    b2QueryFilter filter = b2DefaultQueryFilter();
    filter.maskBits = mask;
    const b2RayResult result =
        b2World_CastRayClosest(_world, pos(origin), vec(translation), filter);
    if (!result.hit)
      return hit;
    hit.hit = true;
    hit.point = vec(result.point);
    hit.normal = vec(result.normal);
    hit.fraction = result.fraction;
    hit.shape = shapeName(result.shapeId);
    hit.body = bodyName(b2Shape_GetBody(result.shapeId));
    return hit;
  }

private:
  PhPhysics2dWorldDesc _desc;
  b2WorldId _world = b2_nullWorldId;
  b2BodyId _ground = b2_nullBodyId;
  std::unordered_map<std::string, b2BodyId> _bodies;
  std::vector<b2BodyId> _bodyIds;
  std::vector<std::string> _bodyNames;
  std::vector<std::string> _shapeNames;
  std::vector<PhPhysics2dContact> _contacts;

  void destroy() {
    if (b2World_IsValid(_world))
      b2DestroyWorld(_world);
    _world = b2_nullWorldId;
    _bodies.clear();
    _bodyIds.clear();
    _bodyNames.clear();
    _shapeNames.clear();
    _contacts.clear();
  }

  std::string bodyName(b2BodyId id) const {
    if (!b2Body_IsValid(id))
      return {};
    const size_t index = untag(b2Body_GetUserData(id));
    return index < _bodyNames.size() ? _bodyNames[index] : std::string();
  }

  std::string shapeName(b2ShapeId id) const {
    if (!b2Shape_IsValid(id))
      return {};
    const size_t index = untag(b2Shape_GetUserData(id));
    return index < _shapeNames.size() ? _shapeNames[index] : std::string();
  }

  void addBody(const PhPhysics2dBody &body) {
    b2BodyDef def = b2DefaultBodyDef();
    def.type = bodyType(body.motion);
    def.position = pos(body.position);
    def.rotation = b2MakeRot(body.angle);
    def.linearVelocity = vec(body.linearVelocity);
    def.angularVelocity = body.angularVelocity;
    def.linearDamping = body.linearDamping;
    def.angularDamping = body.angularDamping;
    def.gravityScale = body.gravityScale;
    def.motionLocks.angularZ = body.fixedRotation;
    def.isBullet = body.bullet;
    def.enableSleep = body.sleepEnabled;
    def.userData = tag(_bodyIds.size());
    const b2BodyId id = b2CreateBody(_world, &def);
    _bodies[body.id] = id;
    _bodyIds.push_back(id);
    _bodyNames.push_back(body.id);

    for (const auto &shape : body.shapes)
      addShape(id, shape);

    if (body.mass > 0.0f && body.motion == PhBody2dMotion::Dynamic) {
      b2MassData mass = b2Body_GetMassData(id);
      // The shapes' inertia, scaled to the mass asked for.
      if (mass.mass > 0.0f)
        mass.rotationalInertia *= body.mass / mass.mass;
      mass.mass = body.mass;
      b2Body_SetMassData(id, mass);
    }
  }

  void addShape(b2BodyId body, const PhPhysics2dShape &shape) {
    b2ShapeDef def = b2DefaultShapeDef();
    def.density = shape.density;
    def.material.friction = shape.friction;
    def.material.restitution = shape.restitution;
    def.isSensor = shape.sensor;
    // Both sides of a sensor have to ask for its events.
    def.enableSensorEvents = true;
    def.enableContactEvents = true;
    def.enableHitEvents = true;
    def.filter.categoryBits = shape.layer;
    def.filter.maskBits = shape.mask;
    def.userData = tag(_shapeNames.size());
    _shapeNames.push_back(shape.id);

    switch (shape.type) {
    case PhShape2dType::Circle: {
      const b2Circle circle{vec(shape.center), std::max(shape.radius, 1e-4f)};
      b2CreateCircleShape(body, &def, &circle);
      break;
    }
    case PhShape2dType::Capsule: {
      const b2Capsule capsule{vec(shape.point0), vec(shape.point1),
                              std::max(shape.radius, 1e-4f)};
      if (b2Distance(capsule.center1, capsule.center2) < 1e-4f) {
        const b2Circle circle{capsule.center1, capsule.radius};
        b2CreateCircleShape(body, &def, &circle);
      } else {
        b2CreateCapsuleShape(body, &def, &capsule);
      }
      break;
    }
    case PhShape2dType::Box:
    case PhShape2dType::Polygon: {
      std::vector<b2Vec2> points;
      for (const auto &p : shape.points)
        points.push_back(vec(p));
      if (points.size() > B2_MAX_POLYGON_VERTICES) {
        PH_LOG_WARN("Box2D: collider {} has {} points; a polygon takes {}",
                    shape.id, points.size(), B2_MAX_POLYGON_VERTICES);
        points.resize(B2_MAX_POLYGON_VERTICES);
      }
      const b2Hull hull =
          b2ComputeHull(points.data(), static_cast<int>(points.size()));
      if (hull.count == 0) {
        PH_LOG_WARN("Box2D: collider {} has no area (its points are in a "
                    "line or too close)",
                    shape.id);
        break;
      }
      const b2Polygon polygon = b2MakePolygon(&hull, shape.radius);
      b2CreatePolygonShape(body, &def, &polygon);
      break;
    }
    }
  }

  b2BodyId bodyOrGround(const std::string &id) const {
    if (id.empty())
      return _ground;
    const auto it = _bodies.find(id);
    return it == _bodies.end() ? b2_nullBodyId : it->second;
  }

  void addJoint(const PhPhysics2dJoint &joint) {
    const b2BodyId a = bodyOrGround(joint.bodyA);
    const b2BodyId b = bodyOrGround(joint.bodyB);
    if (!b2Body_IsValid(a) || !b2Body_IsValid(b))
      return;
    const auto base = [&](b2JointDef &def) {
      def.bodyIdA = a;
      def.bodyIdB = b;
      def.localFrameA = frame(joint.frameA);
      def.localFrameB = frame(joint.frameB);
      def.collideConnected = joint.collideConnected;
    };
    // Box2D takes no limit at or past half a turn.
    const float turn = 0.99f * std::numbers::pi_v<float>;
    switch (joint.type) {
    case PhJoint2dType::Revolute: {
      b2RevoluteJointDef def = b2DefaultRevoluteJointDef();
      base(def.base);
      def.enableLimit = joint.enableLimit;
      def.lowerAngle = std::clamp(joint.lower, -turn, turn);
      def.upperAngle = std::clamp(joint.upper, def.lowerAngle, turn);
      def.enableMotor = joint.enableMotor;
      def.motorSpeed = joint.motorSpeed;
      def.maxMotorTorque = joint.maxMotorForce;
      def.enableSpring = joint.enableSpring;
      def.hertz = joint.hertz;
      def.dampingRatio = joint.dampingRatio;
      b2CreateRevoluteJoint(_world, &def);
      break;
    }
    case PhJoint2dType::Prismatic: {
      b2PrismaticJointDef def = b2DefaultPrismaticJointDef();
      base(def.base);
      def.enableLimit = joint.enableLimit;
      def.lowerTranslation = joint.lower;
      def.upperTranslation = std::max(joint.upper, joint.lower);
      def.enableMotor = joint.enableMotor;
      def.motorSpeed = joint.motorSpeed;
      def.maxMotorForce = joint.maxMotorForce;
      def.enableSpring = joint.enableSpring;
      def.hertz = joint.hertz;
      def.dampingRatio = joint.dampingRatio;
      b2CreatePrismaticJoint(_world, &def);
      break;
    }
    case PhJoint2dType::Distance: {
      b2DistanceJointDef def = b2DefaultDistanceJointDef();
      base(def.base);
      def.length = joint.length;
      def.enableSpring = joint.enableSpring;
      def.hertz = joint.hertz;
      def.dampingRatio = joint.dampingRatio;
      def.enableLimit = joint.enableLimit;
      def.minLength = joint.lower;
      def.maxLength = std::max(joint.upper, joint.lower);
      def.enableMotor = joint.enableMotor;
      def.motorSpeed = joint.motorSpeed;
      def.maxMotorForce = joint.maxMotorForce;
      b2CreateDistanceJoint(_world, &def);
      break;
    }
    case PhJoint2dType::Weld: {
      b2WeldJointDef def = b2DefaultWeldJointDef();
      base(def.base);
      const float hertz = joint.enableSpring ? joint.hertz : 0.0f;
      def.linearHertz = hertz;
      def.angularHertz = hertz;
      def.linearDampingRatio = joint.dampingRatio;
      def.angularDampingRatio = joint.dampingRatio;
      b2CreateWeldJoint(_world, &def);
      break;
    }
    case PhJoint2dType::Wheel: {
      b2WheelJointDef def = b2DefaultWheelJointDef();
      base(def.base);
      def.enableSpring = joint.enableSpring;
      def.hertz = joint.hertz;
      def.dampingRatio = joint.dampingRatio;
      def.enableLimit = joint.enableLimit;
      def.lowerTranslation = joint.lower;
      def.upperTranslation = std::max(joint.upper, joint.lower);
      def.enableMotor = joint.enableMotor;
      def.motorSpeed = joint.motorSpeed;
      def.maxMotorTorque = joint.maxMotorForce;
      b2CreateWheelJoint(_world, &def);
      break;
    }
    }
  }

  void readEvents() {
    const b2ContactEvents contacts = b2World_GetContactEvents(_world);
    // How fast each pair that began this step was meeting.
    struct Hit {
      b2ShapeId a, b;
      b2Pos point;
      b2Vec2 normal;
      float speed;
    };
    std::vector<Hit> hits;
    for (int i = 0; i < contacts.hitCount; ++i) {
      const auto &e = contacts.hitEvents[i];
      hits.push_back(
          {e.shapeIdA, e.shapeIdB, e.point, e.normal, e.approachSpeed});
    }
    const auto hitOf = [&](b2ShapeId a, b2ShapeId b) -> const Hit * {
      for (const auto &h : hits)
        if ((B2_ID_EQUALS(h.a, a) && B2_ID_EQUALS(h.b, b)) ||
            (B2_ID_EQUALS(h.a, b) && B2_ID_EQUALS(h.b, a)))
          return &h;
      return nullptr;
    };
    for (int i = 0; i < contacts.beginCount; ++i) {
      const auto &e = contacts.beginEvents[i];
      if (!b2Shape_IsValid(e.shapeIdA) || !b2Shape_IsValid(e.shapeIdB))
        continue;
      PhPhysics2dContact c;
      c.phase = PhContact2dPhase::Begin;
      c.shapeA = shapeName(e.shapeIdA);
      c.shapeB = shapeName(e.shapeIdB);
      const b2BodyId bodyA = b2Shape_GetBody(e.shapeIdA);
      c.bodyA = bodyName(bodyA);
      c.bodyB = bodyName(b2Shape_GetBody(e.shapeIdB));
      if (b2Contact_IsValid(e.contactId)) {
        const b2ContactData data = b2Contact_GetData(e.contactId);
        const b2Manifold &m = data.manifold;
        c.normal = vec(m.normal);
        if (m.pointCount > 0) {
          const b2Pos centre = b2Body_GetWorldCenter(bodyA);
          c.point = {static_cast<float>(centre.x) + m.points[0].anchorA.x,
                     static_cast<float>(centre.y) + m.points[0].anchorA.y};
        }
      }
      if (const Hit *hit = hitOf(e.shapeIdA, e.shapeIdB)) {
        c.speed = hit->speed;
        c.point = vec(hit->point);
        // From A to B, as this event names them.
        const bool same = B2_ID_EQUALS(hit->a, e.shapeIdA);
        c.normal = same ? vec(hit->normal) : vec(b2Neg(hit->normal));
      }
      _contacts.push_back(std::move(c));
    }
    for (int i = 0; i < contacts.endCount; ++i) {
      const auto &e = contacts.endEvents[i];
      // A destroyed shape's end is not one: the world is rebuilt or the
      // body gone, and what touched it is told nothing.
      if (!b2Shape_IsValid(e.shapeIdA) || !b2Shape_IsValid(e.shapeIdB))
        continue;
      PhPhysics2dContact c;
      c.phase = PhContact2dPhase::End;
      c.shapeA = shapeName(e.shapeIdA);
      c.shapeB = shapeName(e.shapeIdB);
      c.bodyA = bodyName(b2Shape_GetBody(e.shapeIdA));
      c.bodyB = bodyName(b2Shape_GetBody(e.shapeIdB));
      _contacts.push_back(std::move(c));
    }

    const b2SensorEvents sensors = b2World_GetSensorEvents(_world);
    const auto sensorEvent = [&](b2ShapeId sensor, b2ShapeId visitor,
                                 PhContact2dPhase phase) {
      if (!b2Shape_IsValid(sensor) || !b2Shape_IsValid(visitor))
        return;
      PhPhysics2dContact c;
      c.phase = phase;
      c.sensor = true;
      c.shapeA = shapeName(sensor);
      c.shapeB = shapeName(visitor);
      c.bodyA = bodyName(b2Shape_GetBody(sensor));
      c.bodyB = bodyName(b2Shape_GetBody(visitor));
      _contacts.push_back(std::move(c));
    };
    for (int i = 0; i < sensors.beginCount; ++i)
      sensorEvent(sensors.beginEvents[i].sensorShapeId,
                  sensors.beginEvents[i].visitorShapeId,
                  PhContact2dPhase::Begin);
    for (int i = 0; i < sensors.endCount; ++i)
      sensorEvent(sensors.endEvents[i].sensorShapeId,
                  sensors.endEvents[i].visitorShapeId, PhContact2dPhase::End);
  }
};

} // namespace

void phBox2dRouteMessages() {
  b2SetLogCallback(
      [](const char *message) { PH_LOG_INFO("Box2D: {}", message); });
  b2SetAssertCallback([](const char *condition, const char *file,
                         int line) -> int {
    PH_LOG_ERROR("Box2D: assertion {} failed at {}:{}", condition, file, line);
    return 0;
  });
}

std::unique_ptr<PhPhysics2dWorld>
PhBox2dProvider::createWorld(const PhPhysics2dWorldDesc &desc) {
  return std::make_unique<PhBox2dWorld>(desc);
}
