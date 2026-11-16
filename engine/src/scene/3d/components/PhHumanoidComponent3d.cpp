#include "scene/3d/components/PhHumanoidComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"

#include <format>
#include <mutex>

namespace {

// What a figure cannot be retargeted well without (VRM's required bones).
constexpr PhHumanoidBone kRequired[] = {
    PhHumanoidBone::Hips,          PhHumanoidBone::Spine,
    PhHumanoidBone::Head,          PhHumanoidBone::LeftUpperLeg,
    PhHumanoidBone::LeftLowerLeg,  PhHumanoidBone::LeftFoot,
    PhHumanoidBone::RightUpperLeg, PhHumanoidBone::RightLowerLeg,
    PhHumanoidBone::RightFoot,     PhHumanoidBone::LeftUpperArm,
    PhHumanoidBone::LeftLowerArm,  PhHumanoidBone::LeftHand,
    PhHumanoidBone::RightUpperArm, PhHumanoidBone::RightLowerArm,
    PhHumanoidBone::RightHand,
};

} // namespace

struct PhHumanoidComponent3d::Impl {
  std::map<std::string, std::string> bones;
  PhHumanoidMap3d map;

  // What boneNodes() last found, for readers on other threads.
  mutable std::mutex mutex;
  std::map<std::string, std::string> mapping;
  PhStatus status;
};

PhHumanoidComponent3d::PhHumanoidComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Not resolved yet.");
}

PhHumanoidComponent3d::~PhHumanoidComponent3d() = default;

const std::map<std::string, std::string> &
PhHumanoidComponent3d::getBones() const {
  return _impl->bones;
}

void PhHumanoidComponent3d::setBones(
    const std::map<std::string, std::string> &bones) {
  if (_impl->bones == bones)
    return;
  _impl->bones = bones;
  _impl->map.reset();
  notifyPropertyChanged("bones");
}

void PhHumanoidComponent3d::retakeRest() { _impl->map.reset(); }

const PhHumanoidFigure3d &PhHumanoidComponent3d::figure() {
  static const PhHumanoidFigure3d kNone{};
  PhNode3d *node = getNode();
  if (!node)
    return kNone;
  const PhHumanoidFigure3d &figure = _impl->map.resolve(*node, _impl->bones);
  const PhHumanoidNodes3d &nodes = figure.nodes;

  std::map<std::string, std::string> mapping;
  size_t found = 0;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (nodes[b]) {
      mapping[std::string(phHumanoidBoneName(static_cast<PhHumanoidBone>(b)))] =
          nodes[b]->getName();
      ++found;
    }
  std::string missing;
  for (PhHumanoidBone bone : kRequired)
    if (!nodes[static_cast<size_t>(bone)])
      missing +=
          (missing.empty() ? "" : ", ") + std::string(phHumanoidBoneName(bone));
  PhDiagnostic status =
      missing.empty() ? PhDiagnostic::ok(std::format("{} of {} bones.", found,
                                                     kPhHumanoidBoneCount))
                      : PhDiagnostic::warning(std::format(
                            "{} of {} bones; missing {}. Name them in bones.",
                            found, kPhHumanoidBoneCount, missing));
  std::lock_guard lock(_impl->mutex);
  _impl->mapping = std::move(mapping);
  _impl->status.report(std::move(status));
  return figure;
}

void PhHumanoidComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  figure();
}

std::map<std::string, std::string> PhHumanoidComponent3d::getMapping() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->mapping;
}

PhDiagnostic PhHumanoidComponent3d::getStatus() const {
  return _impl->status.get();
}

PH_REGISTRATION {
  PhType<PhHumanoidComponent3d>("HumanoidComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::Unique, true)
      .property(
          "bones", [](const PhHumanoidComponent3d &c) { return c.getBones(); },
          [](PhHumanoidComponent3d &c,
             const std::map<std::string, std::string> &bones) {
            c.setBones(bones);
          })
      .meta(PhMeta::Description,
            "Where the guess from the names is wrong: VRM's bone name "
            "(leftUpperArm) to the node's name, or a path from this node. An "
            "empty name leaves the bone out.")
      .readonly_property("mapping", &PhHumanoidComponent3d::getMapping)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Which node each bone is, named and guessed together.")
      .readonly_property("status", &PhHumanoidComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .method("retakeRest", &PhHumanoidComponent3d::retakeRest)
      .meta(PhMeta::Description,
            "Takes the figure's rest anew from where it stands now: the pose "
            "its bones' turns are measured from when it is retargeted.");
}
