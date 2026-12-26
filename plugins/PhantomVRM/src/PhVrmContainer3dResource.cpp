#include "PhVrmContainer3dResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhLog.hpp>
#include <core/PhRef.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhHumanoidComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include "PhVrmComponent3d.hpp"
#include "PhVrmExpressionsComponent3d.hpp"
#include "PhVrmLookAtComponent3d.hpp"
#include "PhVrmMToonMaterial3dResource.hpp"
#include "PhVrmSpringBoneComponent3d.hpp"

#include <functional>
#include <map>
#include <unordered_map>

std::shared_ptr<const PhVrmModel> PhVrmContainer3dResource::vrm() const {
  const std::string path = sourcePath();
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

std::string PhVrmContainer3dResource::getNodePathOf(int source) const {
  if (source < 0)
    return {};
  for (const auto &node : nodes())
    if (node.source == source)
      return getNodePath(node.id);
  return {};
}

namespace {

template <typename T> T &componentOn(PhNode3d &node) {
  if (auto *found = node.getComponent<T>())
    return *found;
  auto added = std::make_shared<T>();
  T &component = *added;
  node.addComponent(std::move(added));
  return component;
}

} // namespace

void PhVrmContainer3dResource::finishInstance(PhNode3d &root) const {
  const auto model = vrm();
  if (!model)
    return;
  // Every bone, the ones the avatar lacks as "": a guess from the names would
  // take a hair or accessory bone named like one.
  std::map<std::string, std::string> bones;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    bones[std::string(phHumanoidBoneName(static_cast<PhHumanoidBone>(b)))] =
        getNodePathOf(model->bones[b]);
  componentOn<PhHumanoidComponent3d>(root).setBones(bones);
  componentOn<PhVrmComponent3d>(root).setModel(PhRef<PhVrmContainer3dResource>(
      const_cast<PhVrmContainer3dResource *>(this)));
  componentOn<PhVrmLookAtComponent3d>(root);
  if (!model->expressions.empty())
    componentOn<PhVrmExpressionsComponent3d>(root);
  if (!model->springs.empty())
    componentOn<PhVrmSpringBoneComponent3d>(root);

  // Each MToon surface drawn again as its outline, by a second material.
  std::unordered_map<const PhMaterial3dResource *,
                     std::shared_ptr<PhMaterial3dResource>>
      outlineOf;
  for (const auto &entry : materials())
    if (auto *outline = dynamic_cast<PhVrmMToonOutlineMaterial3dResource *>(
            entry.material.get()))
      outlineOf.emplace(outline->surface().get(), entry.material);
  const std::function<void(PhNode3d &)> outline = [&](PhNode3d &node) {
    for (auto *renderer : node.getComponents<PhMeshRendererComponent3d>()) {
      auto materials = renderer->materials();
      if (materials.size() != 1)
        continue;
      if (const auto it = outlineOf.find(materials.front().get());
          it != outlineOf.end()) {
        materials.push_back(it->second);
        renderer->setMaterials(std::move(materials));
      }
    }
    for (auto *child : node.children())
      outline(*child);
  };
  outline(root);
}

std::shared_ptr<PhMaterial3dResource>
PhVrmContainer3dResource::createMaterial(size_t index, const std::string &id,
                                         const Ph3dDecodeMaterial &decoded,
                                         const TextureOf &textureOf) {
  const auto model = vrm();
  if (!model || index >= model->materials.size() || !model->materials[index])
    return nullptr;
  auto material = PhVrmMToonMaterial3dResource::fromVrm(
      *model->materials[index], textureOf,
      part<PhVrmMToonMaterial3dResource>("mat:" + id));
  const std::string outlineId =
      "materials/" + std::to_string(index) + "/outline";
  auto outline = part<PhVrmMToonOutlineMaterial3dResource>("mat:" + outlineId);
  outline->setSurface(PhRef<PhVrmMToonMaterial3dResource>(material));
  const std::string name =
      decoded.name.empty() ? "Material " + std::to_string(index) : decoded.name;
  addMaterial(outlineId, name + " Outline", std::move(outline));
  return material;
}

void PhVrmContainer3dResource::onReload() {
  {
    const std::lock_guard lock(_mutex);
    _modelPath.clear();
  }
  PhSceneContainer3dResource::onReload();
}

Ph3dCodecInterface *
PhVrmContainer3dResource::codecFor(const std::string & /*path*/) const {
  return Ph3dCodecForExtension("glb");
}

PH_REGISTRATION {
  PhType<PhVrmContainer3dResource>("VrmContainer3dResource")
      .module("VRM")
      .constructor<>()
      .base<PhSceneContainer3dResource>()
      .typeMeta(PhMeta::Extensions, "vrm")
      .typeMeta(PhMeta::Preload, false)
      .typeMeta(PhMeta::Description,
                "A VRM avatar: its meshes, materials and skeleton, with the "
                "humanoid bones and terms of use the file gives.");
}
