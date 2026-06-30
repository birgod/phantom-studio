#include "PhMujocoWorld.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <mujoco/mujoco.h>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
constexpr const char *cModelName = "phantom_mujoco";
constexpr const char *cXmlName = "phantom_mujoco.xml";

struct GeomRecord {
  std::string bodyId;
  std::string nodeId;
  std::string colliderId;
};

std::string xmlEscape(const std::string &value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&apos;";
      break;
    default:
      out += c;
      break;
    }
  }
  return out;
}

std::string safeName(const std::string &prefix, int index) {
  return prefix + "_" + std::to_string(index);
}

std::string vec3(const PhVector3f &v) {
  std::ostringstream out;
  out << std::setprecision(9) << v.x() << ' ' << v.y() << ' ' << v.z();
  return out.str();
}

std::string quat(const PhQuaternionf &q) {
  std::ostringstream out;
  out << std::setprecision(9) << q.w() << ' ' << q.x() << ' ' << q.y() << ' '
      << q.z();
  return out.str();
}

std::string sizeForShape(const PhCollisionShapeDesc &shape) {
  std::ostringstream out;
  out << std::setprecision(9);
  switch (shape.type) {
  case PhCollisionShapeType::Box:
    out << std::max(shape.halfExtents.x(), 0.001f) << ' '
        << std::max(shape.halfExtents.y(), 0.001f) << ' '
        << std::max(shape.halfExtents.z(), 0.001f);
    break;
  case PhCollisionShapeType::Sphere:
    out << std::max(shape.radius, 0.001f);
    break;
  case PhCollisionShapeType::Capsule:
    out << std::max(shape.radius, 0.001f) << ' '
        << std::max(shape.height * 0.5f - shape.radius, 0.001f);
    break;
  case PhCollisionShapeType::Cylinder:
    out << std::max(shape.radius, 0.001f) << ' '
        << std::max(shape.height * 0.5f, 0.001f);
    break;
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
  case PhCollisionShapeType::HeightField:
    out << "0.5 0.5 0.5";
    break;
  }
  return out.str();
}

const char *geomTypeForShape(PhCollisionShapeType type) {
  switch (type) {
  case PhCollisionShapeType::Box:
    return "box";
  case PhCollisionShapeType::Sphere:
    return "sphere";
  case PhCollisionShapeType::Capsule:
    return "capsule";
  case PhCollisionShapeType::Cylinder:
    return "cylinder";
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
  case PhCollisionShapeType::HeightField:
    return "box";
  }
  return "box";
}

PhVector3f toVector3(const mjtNum *v) {
  return {static_cast<float>(v[0]), static_cast<float>(v[1]),
          static_cast<float>(v[2])};
}

PhQuaternionf toQuaternion(const mjtNum *q) {
  return {static_cast<float>(q[0]), static_cast<float>(q[1]),
          static_cast<float>(q[2]), static_cast<float>(q[3])};
}

void setFreeJointState(const mjModel *model, mjData *data, int qposAdr,
                       int qvelAdr, const PhTransformf &transform,
                       const PhVector3f &linearVelocity,
                       const PhVector3f &angularVelocity) {
  if (!model || !data || qposAdr < 0 || qvelAdr < 0)
    return;

  data->qpos[qposAdr + 0] = transform.position().x();
  data->qpos[qposAdr + 1] = transform.position().y();
  data->qpos[qposAdr + 2] = transform.position().z();
  data->qpos[qposAdr + 3] = transform.rotation().w();
  data->qpos[qposAdr + 4] = transform.rotation().x();
  data->qpos[qposAdr + 5] = transform.rotation().y();
  data->qpos[qposAdr + 6] = transform.rotation().z();
  data->qvel[qvelAdr + 0] = linearVelocity.x();
  data->qvel[qvelAdr + 1] = linearVelocity.y();
  data->qvel[qvelAdr + 2] = linearVelocity.z();
  data->qvel[qvelAdr + 3] = angularVelocity.x();
  data->qvel[qvelAdr + 4] = angularVelocity.y();
  data->qvel[qvelAdr + 5] = angularVelocity.z();
  mj_normalizeQuat(model, data->qpos);
}

void setMocapState(const mjModel *model, mjData *data, int mocapId,
                   const PhTransformf &transform) {
  if (!model || !data || mocapId < 0)
    return;

  data->mocap_pos[3 * mocapId + 0] = transform.position().x();
  data->mocap_pos[3 * mocapId + 1] = transform.position().y();
  data->mocap_pos[3 * mocapId + 2] = transform.position().z();
  data->mocap_quat[4 * mocapId + 0] = transform.rotation().w();
  data->mocap_quat[4 * mocapId + 1] = transform.rotation().x();
  data->mocap_quat[4 * mocapId + 2] = transform.rotation().y();
  data->mocap_quat[4 * mocapId + 3] = transform.rotation().z();
}
} // namespace

struct PhMujocoWorld::Impl {
  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string bodyName;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    int bodyIndex = -1;
    int qposAdr = -1;
    int qvelAdr = -1;
    int mocapId = -1;
  };

  explicit Impl(const PhPhysicsWorldDesc &worldDesc) : desc(worldDesc) {}

  ~Impl() { clearModel(); }

  void clearModel() {
    if (data) {
      mj_deleteData(data);
      data = nullptr;
    }
    if (model) {
      mj_deleteModel(model);
      model = nullptr;
    }
    bodiesById.clear();
    geomRecordsById.clear();
    contactEvents.clear();
  }

  void buildMaps(const PhPhysicsSceneSnapshot &snapshot) {
    desc = snapshot.world;
    shapesById.clear();
    materialsById.clear();
    collidersByNodeId.clear();
    for (const auto &shape : snapshot.shapes)
      shapesById[shape.shapeId] = shape;
    for (const auto &material : snapshot.materials)
      materialsById[material.materialId] = material;
    for (const auto &collider : snapshot.colliders)
      collidersByNodeId[collider.nodeId].push_back(collider);
  }

  std::string buildXml(const PhPhysicsSceneSnapshot &snapshot) {
    std::ostringstream xml;
    xml << "<mujoco model=\"" << cModelName << "\">\n";
    xml << "  <compiler angle=\"radian\" autolimits=\"true\"/>\n";
    xml << "  <option timestep=\"0.0166666667\" gravity=\""
        << vec3(snapshot.world.gravity) << "\"/>\n";
    xml << "  <worldbody>\n";

    int bodyIndex = 0;
    int geomIndex = 0;
    for (const auto &body : snapshot.bodies) {
      auto colliderIt = collidersByNodeId.find(body.nodeId);
      if (colliderIt == collidersByNodeId.end())
        continue;

      const auto bodyName = safeName("body", bodyIndex++);
      bodyNamesById[body.bodyId] = bodyName;
      xml << "    <body name=\"" << xmlEscape(bodyName) << "\" pos=\""
          << vec3(body.worldTransform.position()) << "\" quat=\""
          << quat(body.worldTransform.rotation()) << "\"";
      if (body.motion == PhPhysicsBodyMotion::Kinematic)
        xml << " mocap=\"true\"";
      xml << ">\n";
      if (body.motion == PhPhysicsBodyMotion::Dynamic)
        xml << "      <freejoint/>\n";

      bool wroteMass = false;
      for (const auto &collider : colliderIt->second) {
        auto shapeIt = shapesById.find(collider.shapeId);
        if (shapeIt == shapesById.end())
          continue;
        const auto &shape = shapeIt->second;
        const auto geomName = safeName("geom", geomIndex++);
        geomRecordsByName[geomName] = {body.bodyId, body.nodeId,
                                       collider.colliderId};

        float friction = 0.6f;
        auto materialIt = materialsById.find(collider.materialId);
        if (materialIt != materialsById.end())
          friction = materialIt->second.friction;

        xml << "      <geom name=\"" << xmlEscape(geomName) << "\" type=\""
            << geomTypeForShape(shape.type) << "\" size=\""
            << sizeForShape(shape) << "\" pos=\""
            << vec3(collider.localTransform.position()) << "\" quat=\""
            << quat(collider.localTransform.rotation()) << "\" friction=\""
            << std::setprecision(9) << friction << " 0.005 0.0001\"";
        if (collider.trigger)
          xml << " contype=\"0\" conaffinity=\"0\"";
        if (body.motion == PhPhysicsBodyMotion::Dynamic && !wroteMass) {
          xml << " mass=\"" << std::max(body.mass, 0.001f) << "\"";
          wroteMass = true;
        }
        xml << "/>\n";
      }
      xml << "    </body>\n";
    }

    xml << "  </worldbody>\n";
    xml << "</mujoco>\n";
    return xml.str();
  }

  void indexModel(const PhPhysicsSceneSnapshot &snapshot) {
    bodiesById.clear();
    geomRecordsById.clear();

    for (const auto &[geomName, record] : geomRecordsByName) {
      const int geomId = mj_name2id(model, mjOBJ_GEOM, geomName.c_str());
      if (geomId >= 0)
        geomRecordsById[geomId] = record;
    }

    for (const auto &bodyDesc : snapshot.bodies) {
      auto nameIt = bodyNamesById.find(bodyDesc.bodyId);
      if (nameIt == bodyNamesById.end())
        continue;

      BodyRecord record;
      record.bodyId = bodyDesc.bodyId;
      record.nodeId = bodyDesc.nodeId;
      record.bodyName = nameIt->second;
      record.motion = bodyDesc.motion;
      record.bodyIndex = mj_name2id(model, mjOBJ_BODY, record.bodyName.c_str());
      if (record.bodyIndex < 0)
        continue;
      record.mocapId = model->body_mocapid[record.bodyIndex];

      for (int joint = 0; joint < model->njnt; ++joint) {
        if (model->jnt_bodyid[joint] == record.bodyIndex &&
            model->jnt_type[joint] == mjJNT_FREE) {
          record.qposAdr = model->jnt_qposadr[joint];
          record.qvelAdr = model->jnt_dofadr[joint];
          break;
        }
      }
      bodiesById[record.bodyId] = std::move(record);
    }
  }

  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &snapshot) {
    clearModel();
    buildMaps(snapshot);
    bodyNamesById.clear();
    geomRecordsByName.clear();

    const std::string xml = buildXml(snapshot);
    char error[2048] = {};
    mjSpec *spec =
        mj_parseXMLString(xml.c_str(), nullptr, error, sizeof(error));
    if (!spec)
      return;

    model = mj_compile(spec, nullptr);
    mj_deleteSpec(spec);
    if (!model)
      return;

    model->opt.gravity[0] = desc.gravity.x();
    model->opt.gravity[1] = desc.gravity.y();
    model->opt.gravity[2] = desc.gravity.z();
    data = mj_makeData(model);
    if (!data) {
      mj_deleteModel(model);
      model = nullptr;
      return;
    }

    indexModel(snapshot);
    for (const auto &body : snapshot.bodies) {
      auto recordIt = bodiesById.find(body.bodyId);
      if (recordIt == bodiesById.end())
        continue;
      if (body.motion == PhPhysicsBodyMotion::Kinematic) {
        setMocapState(model, data, recordIt->second.mocapId,
                      body.worldTransform);
      } else {
        setFreeJointState(model, data, recordIt->second.qposAdr,
                          recordIt->second.qvelAdr, body.worldTransform,
                          body.linearVelocity, body.angularVelocity);
      }
    }
    mj_forward(model, data);
  }

  bool topologyMatches(const PhPhysicsSceneSnapshot &snapshot) const {
    if (!model || !data || snapshot.bodies.size() != bodiesById.size())
      return false;
    for (const auto &body : snapshot.bodies) {
      auto it = bodiesById.find(body.bodyId);
      if (it == bodiesById.end() || it->second.nodeId != body.nodeId ||
          it->second.motion != body.motion)
        return false;
    }
    return true;
  }

  void collectContacts() {
    contactEvents.clear();
    if (!model || !data)
      return;

    for (int i = 0; i < data->ncon; ++i) {
      const mjContact &contact = data->contact[i];
      auto aIt = geomRecordsById.find(contact.geom1);
      auto bIt = geomRecordsById.find(contact.geom2);
      if (aIt == geomRecordsById.end() || bIt == geomRecordsById.end())
        continue;

      PhPhysicsContactEvent event;
      event.bodyA = aIt->second.bodyId;
      event.bodyB = bIt->second.bodyId;
      event.colliderA = aIt->second.colliderId;
      event.colliderB = bIt->second.colliderId;
      event.point = toVector3(contact.pos);
      event.normal = toVector3(contact.frame);
      contactEvents.push_back(std::move(event));
    }
  }

  PhPhysicsWorldDesc desc;
  mjModel *model = nullptr;
  mjData *data = nullptr;
  std::unordered_map<std::string, PhCollisionShapeDesc> shapesById;
  std::unordered_map<std::string, PhPhysicsMaterialDesc> materialsById;
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByNodeId;
  std::unordered_map<std::string, std::string> bodyNamesById;
  std::unordered_map<std::string, GeomRecord> geomRecordsByName;
  std::unordered_map<std::string, BodyRecord> bodiesById;
  std::unordered_map<int, GeomRecord> geomRecordsById;
  std::vector<PhPhysicsContactEvent> contactEvents;
};

PhMujocoWorld::PhMujocoWorld(const PhPhysicsWorldDesc &desc)
    : _impl(std::make_unique<Impl>(desc)) {}

PhMujocoWorld::~PhMujocoWorld() = default;

void PhMujocoWorld::rebuild(const PhPhysicsSceneSnapshot &snapshot) {
  _impl->rebuildFromSnapshot(snapshot);
}

void PhMujocoWorld::syncFromScene(const PhPhysicsSceneSnapshot &snapshot) {
  if (!_impl->topologyMatches(snapshot)) {
    _impl->rebuildFromSnapshot(snapshot);
    return;
  }

  _impl->buildMaps(snapshot);
  if (!_impl->model || !_impl->data)
    return;
  _impl->model->opt.gravity[0] = snapshot.world.gravity.x();
  _impl->model->opt.gravity[1] = snapshot.world.gravity.y();
  _impl->model->opt.gravity[2] = snapshot.world.gravity.z();

  for (const auto &body : snapshot.bodies) {
    auto recordIt = _impl->bodiesById.find(body.bodyId);
    if (recordIt == _impl->bodiesById.end())
      continue;
    const auto &record = recordIt->second;
    if (body.motion == PhPhysicsBodyMotion::Kinematic) {
      setMocapState(_impl->model, _impl->data, record.mocapId,
                    body.worldTransform);
    }
  }
  mj_forward(_impl->model, _impl->data);
}

void PhMujocoWorld::step(double fixedDt) {
  if (!_impl->model || !_impl->data || fixedDt <= 0.0)
    return;

  const int substeps = std::max(1, _impl->desc.substeps);
  _impl->model->opt.timestep = fixedDt / static_cast<double>(substeps);
  for (int i = 0; i < substeps; ++i)
    mj_step(_impl->model, _impl->data);
  _impl->collectContacts();
}

void PhMujocoWorld::writeBack(PhPhysicsWriteBack &out) {
  if (!_impl->model || !_impl->data)
    return;

  for (const auto &[_, record] : _impl->bodiesById) {
    if (record.motion == PhPhysicsBodyMotion::Static || record.bodyIndex < 0)
      continue;

    PhPhysicsBodyWriteBack body;
    body.bodyId = record.bodyId;
    body.nodeId = record.nodeId;
    body.worldTransform.setPosition(
        toVector3(&_impl->data->xpos[3 * record.bodyIndex]));
    body.worldTransform.setRotation(
        toQuaternion(&_impl->data->xquat[4 * record.bodyIndex]));
    body.transformIsWorld = true;
    body.hasTransform = true;

    mjtNum velocity[6] = {};
    mj_objectVelocity(_impl->model, _impl->data, mjOBJ_BODY, record.bodyIndex,
                      velocity, 0);
    body.angularVelocity = toVector3(velocity);
    body.linearVelocity = toVector3(velocity + 3);
    body.hasVelocity = true;
    out.bodies.push_back(std::move(body));
  }
}

PhPhysicsRaycastResult
PhMujocoWorld::raycast(const PhPhysicsRaycastQuery &query) {
  PhPhysicsRaycastResult result;
  if (!_impl->model || !_impl->data || query.distance <= 0.0f ||
      query.direction.squaredNorm() <= 0.0f)
    return result;

  const auto direction = query.direction.normalized();
  const mjtNum origin[3] = {query.origin.x(), query.origin.y(),
                            query.origin.z()};
  const mjtNum ray[3] = {direction.x(), direction.y(), direction.z()};
  int geomId = -1;
  mjtNum normal[3] = {};
  const mjtNum distance = mj_ray(_impl->model, _impl->data, origin, ray,
                                 nullptr, 1, -1, &geomId, normal);
  if (distance < 0.0 || distance > query.distance || geomId < 0)
    return result;

  auto recordIt = _impl->geomRecordsById.find(geomId);
  if (recordIt == _impl->geomRecordsById.end())
    return result;

  result.hit = true;
  result.closest.bodyId = recordIt->second.bodyId;
  result.closest.nodeId = recordIt->second.nodeId;
  result.closest.colliderId = recordIt->second.colliderId;
  result.closest.distance = static_cast<float>(distance);
  result.closest.position = query.origin + direction * result.closest.distance;
  result.closest.normal = toVector3(normal);
  return result;
}

std::vector<PhPhysicsContactEvent> PhMujocoWorld::drainContactEvents() {
  auto events = std::move(_impl->contactEvents);
  _impl->contactEvents.clear();
  return events;
}
