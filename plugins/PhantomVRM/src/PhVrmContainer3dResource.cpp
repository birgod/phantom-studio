#include "PhVrmContainer3dResource.hpp"

#include <codec/PhCodecs.hpp>
#include <core/PhLog.hpp>
#include <core/PhRef.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhHumanoidComponent3d.hpp>
#include "PhVrmComponent3d.hpp"

#include <map>
#include <unordered_map>

std::shared_ptr<const PhVrmModel> PhVrmContainer3dResource::getVrm() const {
  const std::string path = getSourcePath();
  const std::lock_guard lock(_mutex);
  if (path != _modelPath) {
    _modelPath = path;
    auto model = path.empty() ? std::nullopt : phReadVrm(path);
    if (!model && !path.empty())
      PH_LOG_WARN("'{}' is a glTF binary without a VRM in it: it is shown as "
                  "a plain model",
                  path);
    _model =
        model ? std::make_shared<const PhVrmModel>(std::move(*model)) : nullptr;
  }
  return _model;
}

void PhVrmContainer3dResource::finishInstance(PhNode3d &root) const {
  const auto model = getVrm();
  if (!model)
    return;

  std::unordered_map<int, std::string> idOf;
  for (const auto &node : getNodes())
    if (node.source >= 0)
      idOf.emplace(node.source, node.id);
  // Every bone, the ones the avatar lacks as "": a guess from the names would
  // take a hair or accessory bone named like one.
  std::map<std::string, std::string> bones;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    const auto id = idOf.find(model->bones[b]);
    bones[std::string(phHumanoidBoneName(static_cast<PhHumanoidBone>(b)))] =
        id == idOf.end() ? std::string{} : getNodePath(id->second);
  }
  auto *humanoid = root.getComponent<PhHumanoidComponent3d>();
  if (!humanoid) {
    auto added = std::make_shared<PhHumanoidComponent3d>();
    humanoid = added.get();
    root.addComponent(std::move(added));
  }
  humanoid->setBones(bones);

  auto vrm = std::make_shared<PhVrmComponent3d>();
  vrm->setModel(PhRef<PhVrmContainer3dResource>(
      const_cast<PhVrmContainer3dResource *>(this)));
  root.addComponent(std::move(vrm));
}

Ph3dCodecInterface *
PhVrmContainer3dResource::codecFor(const std::string & /*path*/) const {
  return Ph3dCodecForExtension("glb");
}

PH_REGISTRATION {
  PhType<PhVrmContainer3dResource>("VrmContainer3dResource")
      .module("VRM")
      .constructor<>()
      .base_class<PhSceneContainer3dResource>()
      .type_meta(PhMeta::Extensions, "vrm")
      .type_meta(PhMeta::Preload, false)
      .type_meta(PhMeta::Description,
                 "A VRM avatar: its meshes, materials and skeleton, with the "
                 "humanoid bones and terms of use the file gives.");
}
