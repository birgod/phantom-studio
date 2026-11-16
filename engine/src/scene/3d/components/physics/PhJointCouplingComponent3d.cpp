#include "scene/3d/components/physics/PhJointCouplingComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"

#include <vector>

struct PhJointCouplingComponent3d::Impl {
  PhRef<PhJointComponent3d> jointA;
  PhRef<PhJointComponent3d> jointB;
  std::array<float, 5> polycoef{{0.0f, 1.0f, 0.0f, 0.0f, 0.0f}};
  PhRef<PhPhysicsSettingsResource> settings;
};

PhJointCouplingComponent3d::PhJointCouplingComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhJointCouplingComponent3d::~PhJointCouplingComponent3d() = default;

PhRef<PhJointComponent3d> PhJointCouplingComponent3d::getJointA() const {
  return _impl->jointA;
}

void PhJointCouplingComponent3d::setJointA(PhRef<PhJointComponent3d> joint) {
  _impl->jointA = std::move(joint);
  notifyPropertyChanged("jointA");
}

PhRef<PhJointComponent3d> PhJointCouplingComponent3d::getJointB() const {
  return _impl->jointB;
}

void PhJointCouplingComponent3d::setJointB(PhRef<PhJointComponent3d> joint) {
  _impl->jointB = std::move(joint);
  notifyPropertyChanged("jointB");
}

const std::array<float, 5> &PhJointCouplingComponent3d::getPolycoef() const {
  return _impl->polycoef;
}

void PhJointCouplingComponent3d::setPolycoef(
    const std::array<float, 5> &polycoef) {
  _impl->polycoef = polycoef;
  notifyPropertyChanged("polycoef");
}

PhRef<PhPhysicsSettingsResource>
PhJointCouplingComponent3d::getSettings() const {
  return _impl->settings;
}

void PhJointCouplingComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

PH_REGISTRATION {
  PhType<PhJointCouplingComponent3d>("JointCouplingComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Joint Coupling")
      .type_meta(PhMeta::PresetCategory, "Physics")
      // A coupling is an equality between joint coordinates; the same feature
      // that carries joint constraints carries it.
      .type_meta(PhMeta::RequiresFeature, "Joints")
      .property("jointA", &PhJointCouplingComponent3d::getJointA,
                &PhJointCouplingComponent3d::setJointA)
      .property("jointB", &PhJointCouplingComponent3d::getJointB,
                &PhJointCouplingComponent3d::setJointB)
      // Reflected as a plain float list so it serializes without a value-object
      // container; the fixed five coefficients pad or truncate on load.
      .property(
          "polycoef",
          [](const PhJointCouplingComponent3d &c) {
            const auto &p = c.getPolycoef();
            return std::vector<float>(p.begin(), p.end());
          },
          [](PhJointCouplingComponent3d &c, const std::vector<float> &v) {
            std::array<float, 5> p{{0.0f, 0.0f, 0.0f, 0.0f, 0.0f}};
            for (size_t i = 0; i < p.size() && i < v.size(); ++i)
              p[i] = v[i];
            c.setPolycoef(p);
          })
      .property("settings", &PhJointCouplingComponent3d::getSettings,
                &PhJointCouplingComponent3d::setSettings)
      .meta(PhMeta::NoClaim, true);
}
