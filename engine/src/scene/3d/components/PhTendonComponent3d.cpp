#include "PhTendonComponent3d.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode3d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhReflection.hpp"
#include "PhRigidBodyComponent3d.hpp"
#include <algorithm>
#include <vector>

struct PhTendonComponent3d::Impl {
  std::vector<PhPhysicsTendonAttachment> attachments;
  std::vector<PhPhysicsTendonJointTerm> jointTerms;
  float minLength = 0.0f;
  float maxLength = 0.0f;
};

PhTendonComponent3d::PhTendonComponent3d() : _impl(std::make_unique<Impl>()) {}

PhTendonComponent3d::~PhTendonComponent3d() = default;

const std::vector<PhPhysicsTendonAttachment> &
PhTendonComponent3d::getAttachments() const {
  return _impl->attachments;
}

void PhTendonComponent3d::setAttachments(
    std::vector<PhPhysicsTendonAttachment> attachments) {
  _impl->attachments = std::move(attachments);
  notifyPropertyChanged("attachments");
}

const std::vector<PhPhysicsTendonJointTerm> &
PhTendonComponent3d::getJointTerms() const {
  return _impl->jointTerms;
}

void PhTendonComponent3d::setJointTerms(
    std::vector<PhPhysicsTendonJointTerm> terms) {
  _impl->jointTerms = std::move(terms);
  notifyPropertyChanged("jointTerms");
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
  std::vector<PhVector3f> points;
  points.reserve(_impl->attachments.size());
  for (const auto &attachment : _impl->attachments) {
    auto *node = nodeForBodyId(attachment.bodyId);
    if (!node)
      return; // an incomplete path would draw a cable that is not there
    const auto &local = attachment.localAnchor;
    const auto p = node->getWorldMatrix() *
                   PhVector4f(local.x(), local.y(), local.z(), 1.0f);
    points.emplace_back(p(0), p(1), p(2));
  }
  if (points.size() < 2)
    return;

  // A taut cord along the path, with small solid spheres at the attachment
  // points (MuJoCo's spatial-tendon look). Sphere radius scales with the total
  // length so it reads at any model scale.
  const PhColor color(0.92f, 0.92f, 0.96f, 1.0f);
  float span = 0.0f;
  for (size_t i = 1; i < points.size(); ++i)
    span += (points[i] - points[i - 1]).norm();
  const float siteRadius = std::clamp(span * 0.02f, 0.004f, 0.05f);
  for (size_t i = 1; i < points.size(); ++i)
    context.batch.addLine(points[i - 1], points[i], 3.5f, color);
  for (const auto &point : points)
    context.batch.addSphere(point, siteRadius, color);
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
      .property("attachments", &PhTendonComponent3d::getAttachments,
                &PhTendonComponent3d::setAttachments)
      .property("jointTerms", &PhTendonComponent3d::getJointTerms,
                &PhTendonComponent3d::setJointTerms)
      .property("minLength", &PhTendonComponent3d::getMinLength,
                &PhTendonComponent3d::setMinLength)
      .property("maxLength", &PhTendonComponent3d::getMaxLength,
                &PhTendonComponent3d::setMaxLength);
}
