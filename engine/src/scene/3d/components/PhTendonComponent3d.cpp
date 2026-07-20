#include "PhTendonComponent3d.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include <algorithm>
#include "PhNode3d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhReflection.hpp"
#include "PhRigidBodyComponent3d.hpp"

struct PhTendonComponent3d::Impl {
  std::string bodyAId;
  PhVector3f localAnchorA{0.0f, 0.0f, 0.0f};
  std::string bodyBId;
  PhVector3f localAnchorB{0.0f, 0.0f, 0.0f};
  float minLength = 0.0f;
  float maxLength = 0.0f;
};

PhTendonComponent3d::PhTendonComponent3d() : _impl(std::make_unique<Impl>()) {}

PhTendonComponent3d::~PhTendonComponent3d() = default;

const std::string &PhTendonComponent3d::getBodyAId() const {
  return _impl->bodyAId;
}
void PhTendonComponent3d::setBodyAId(const std::string &id) {
  _impl->bodyAId = id;
  notifyPropertyChanged("bodyAId");
}
PhVector3f PhTendonComponent3d::getLocalAnchorA() const {
  return _impl->localAnchorA;
}
void PhTendonComponent3d::setLocalAnchorA(const PhVector3f &anchor) {
  _impl->localAnchorA = anchor;
  notifyPropertyChanged("localAnchorA");
}

const std::string &PhTendonComponent3d::getBodyBId() const {
  return _impl->bodyBId;
}
void PhTendonComponent3d::setBodyBId(const std::string &id) {
  _impl->bodyBId = id;
  notifyPropertyChanged("bodyBId");
}
PhVector3f PhTendonComponent3d::getLocalAnchorB() const {
  return _impl->localAnchorB;
}
void PhTendonComponent3d::setLocalAnchorB(const PhVector3f &anchor) {
  _impl->localAnchorB = anchor;
  notifyPropertyChanged("localAnchorB");
}

float PhTendonComponent3d::getMinLength() const { return _impl->minLength; }
void PhTendonComponent3d::setMinLength(float length) {
  if (_impl->minLength == length)
    return;
  _impl->minLength = length;
  notifyPropertyChanged("minLength");
}
float PhTendonComponent3d::getMaxLength() const { return _impl->maxLength; }
void PhTendonComponent3d::setMaxLength(float length) {
  if (_impl->maxLength == length)
    return;
  _impl->maxLength = length;
  notifyPropertyChanged("maxLength");
}

namespace {
PhNode3d *nodeForBodyId(const std::string &id) {
  if (id.empty())
    return nullptr;
  if (auto *obj = PhObjectRegistry::resolve(id))
    if (auto *body = dynamic_cast<PhRigidBodyComponent3d *>(obj))
      return body->getNode();
  return nullptr;
}
} // namespace

void PhTendonComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  auto *na = nodeForBodyId(_impl->bodyAId);
  auto *nb = nodeForBodyId(_impl->bodyBId);
  if (!na || !nb)
    return;

  auto worldPoint = [](PhNode3d *node, const PhVector3f &local) {
    const auto p = node->getWorldMatrix() *
                   PhVector4f(local.x(), local.y(), local.z(), 1.0f);
    return PhVector3f(p(0), p(1), p(2));
  };
  const PhVector3f pa = worldPoint(na, _impl->localAnchorA);
  const PhVector3f pb = worldPoint(nb, _impl->localAnchorB);

  // A taut cord between the two attachment sites, drawn as a rounded capsule
  // line with small solid site spheres at each end (MuJoCo's spatial-tendon look
  // for a two-site tendon). Sphere radius scales with the cord length so it
  // reads at any model scale.
  const PhColor color(0.92f, 0.92f, 0.96f, 1.0f);
  const float span = (pb - pa).norm();
  const float siteRadius = std::clamp(span * 0.02f, 0.004f, 0.05f);
  context.batch.addLine(pa, pb, 3.5f, color);
  context.batch.addSphere(pa, siteRadius, color);
  context.batch.addSphere(pb, siteRadius, color);
}

PH_REGISTRATION {
  PhType<PhTendonComponent3d>("PhTendonComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Tendon")
      .type_meta("presetCategory", "Physics")
      // Inert on a backend without it; the panel says so rather than letting it
      // look configured.
      .type_meta("requiresFeature", "Tendons")
      .property("bodyAId", &PhTendonComponent3d::getBodyAId,
                &PhTendonComponent3d::setBodyAId)
      .property("localAnchorA", &PhTendonComponent3d::getLocalAnchorA,
                &PhTendonComponent3d::setLocalAnchorA)
      .property("bodyBId", &PhTendonComponent3d::getBodyBId,
                &PhTendonComponent3d::setBodyBId)
      .property("localAnchorB", &PhTendonComponent3d::getLocalAnchorB,
                &PhTendonComponent3d::setLocalAnchorB)
      .property("minLength", &PhTendonComponent3d::getMinLength,
                &PhTendonComponent3d::setMinLength)
      .property("maxLength", &PhTendonComponent3d::getMaxLength,
                &PhTendonComponent3d::setMaxLength);
}
