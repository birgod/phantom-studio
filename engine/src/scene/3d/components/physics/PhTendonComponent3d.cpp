#include "scene/3d/components/physics/PhTendonComponent3d.hpp"

#include "core/PhObjectRegistry.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"

#include <algorithm>
#include <vector>

struct PhTendonComponent3d::Impl {
  std::vector<PhPhysicsTendonAttachment> attachments;
  std::vector<PhPhysicsTendonJointTerm> jointTerms;
  float minLength = 0.0f;
  float maxLength = 0.0f;
  float stiffness = 0.0f;
  float damping = 0.0f;
  float springMinLength = 0.0f;
  float springMaxLength = 0.0f;
  float springYield = 0.0f;
  PhPhysicsTendonTensionReference tensionReference =
      PhPhysicsTendonTensionReference::Mean;
  PhRef<PhPhysicsSettingsResource> settings;
  PhRef<PhPhysicsSettingsResource> frictionSettings;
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

float PhTendonComponent3d::getStiffness() const { return _impl->stiffness; }
void PhTendonComponent3d::setStiffness(float stiffness) {
  if (_impl->stiffness == stiffness)
    return;
  _impl->stiffness = stiffness;
  notifyPropertyChanged("stiffness");
}
float PhTendonComponent3d::getDamping() const { return _impl->damping; }
void PhTendonComponent3d::setDamping(float damping) {
  if (_impl->damping == damping)
    return;
  _impl->damping = damping;
  notifyPropertyChanged("damping");
}
float PhTendonComponent3d::getSpringMinLength() const {
  return _impl->springMinLength;
}
void PhTendonComponent3d::setSpringMinLength(float length) {
  if (_impl->springMinLength == length)
    return;
  _impl->springMinLength = length;
  notifyPropertyChanged("springMinLength");
}
float PhTendonComponent3d::getSpringMaxLength() const {
  return _impl->springMaxLength;
}
void PhTendonComponent3d::setSpringMaxLength(float length) {
  if (_impl->springMaxLength == length)
    return;
  _impl->springMaxLength = length;
  notifyPropertyChanged("springMaxLength");
}
float PhTendonComponent3d::getSpringYield() const { return _impl->springYield; }
void PhTendonComponent3d::setSpringYield(float yield) {
  yield = std::max(0.0f, yield);
  if (_impl->springYield == yield)
    return;
  _impl->springYield = yield;
  notifyPropertyChanged("springYield");
}

PhPhysicsTendonTensionReference
PhTendonComponent3d::getTensionReference() const {
  return _impl->tensionReference;
}
void PhTendonComponent3d::setTensionReference(
    PhPhysicsTendonTensionReference reference) {
  if (_impl->tensionReference == reference)
    return;
  _impl->tensionReference = reference;
  notifyPropertyChanged("tensionReference");
}

PhRef<PhPhysicsSettingsResource> PhTendonComponent3d::getSettings() const {
  return _impl->settings;
}
void PhTendonComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

PhRef<PhPhysicsSettingsResource>
PhTendonComponent3d::getFrictionSettings() const {
  return _impl->frictionSettings;
}
void PhTendonComponent3d::setFrictionSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->frictionSettings.get() == settings.get())
    return;
  _impl->frictionSettings = std::move(settings);
  notifyPropertyChanged("frictionSettings");
}

namespace {
constexpr float tendonAttachmentRadius = 0.01f;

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
  points.reserve(_impl->attachments.size() * 2);
  for (const auto &attachment : _impl->attachments) {
    auto *node = nodeForBodyId(attachment.bodyId);
    if (!node)
      return; // an incomplete path would draw a cable that is not there
    const auto &local = attachment.localAnchor;
    const auto p = node->getWorldMatrix() *
                   PhVector4f(local.x(), local.y(), local.z(), 1.0f);
    points.emplace_back(p(0), p(1), p(2));
    if (attachment.wrappingActive) {
      const auto &exit = attachment.localExitAnchor;
      const auto q = node->getWorldMatrix() *
                     PhVector4f(exit.x(), exit.y(), exit.z(), 1.0f);
      points.emplace_back(q(0), q(1), q(2));
    }
  }
  if (points.size() < 2)
    return;

  // A taut cord along the path, with fixed-size solid spheres at the attachment
  // points (MuJoCo's spatial-tendon look).
  const PhColor color(0.92f, 0.92f, 0.96f, 1.0f);
  for (size_t i = 1; i < points.size(); ++i)
    context.batch.addLine(points[i - 1], points[i], 3.5f, color);
  for (const auto &point : points)
    context.batch.addSphere(point, tendonAttachmentRadius, color);
}

PH_REGISTRATION {
  PhType<PhTendonComponent3d>("TendonComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Tendon")
      .type_meta(PhMeta::PresetCategory, "Physics")
      // Inert on a backend without it; the panel says so rather than letting it
      // look configured.
      .type_meta(PhMeta::RequiresFeature, "Tendons")
      .property("attachments", &PhTendonComponent3d::getAttachments,
                &PhTendonComponent3d::setAttachments)
      .property("jointTerms", &PhTendonComponent3d::getJointTerms,
                &PhTendonComponent3d::setJointTerms)
      .property("minLength", &PhTendonComponent3d::getMinLength,
                &PhTendonComponent3d::setMinLength)
      .property("maxLength", &PhTendonComponent3d::getMaxLength,
                &PhTendonComponent3d::setMaxLength)
      .property("stiffness", &PhTendonComponent3d::getStiffness,
                &PhTendonComponent3d::setStiffness)
      .property("damping", &PhTendonComponent3d::getDamping,
                &PhTendonComponent3d::setDamping)
      .property("springMinLength", &PhTendonComponent3d::getSpringMinLength,
                &PhTendonComponent3d::setSpringMinLength)
      .property("springMaxLength", &PhTendonComponent3d::getSpringMaxLength,
                &PhTendonComponent3d::setSpringMaxLength)
      .property("springYield", &PhTendonComponent3d::getSpringYield,
                &PhTendonComponent3d::setSpringYield)
      .property("tensionReference", &PhTendonComponent3d::getTensionReference,
                &PhTendonComponent3d::setTensionReference)
      .property("settings", &PhTendonComponent3d::getSettings,
                &PhTendonComponent3d::setSettings)
      .meta(PhMeta::NoClaim, true)
      .property("frictionSettings", &PhTendonComponent3d::getFrictionSettings,
                &PhTendonComponent3d::setFrictionSettings)
      .meta(PhMeta::NoClaim, true);
}
