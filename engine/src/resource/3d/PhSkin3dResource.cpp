#include "resource/3d/PhSkin3dResource.hpp"

#include "reflection/PhReflection.hpp"

void PhSkin3dResource::setJoints(std::vector<Joint> joints) {
  _joints = std::move(joints);
  markDirty();
  incrementVersion();
  notifyPropertyChanged("jointPaths");
}

std::vector<std::string> PhSkin3dResource::getJointPaths() const {
  std::vector<std::string> paths;
  paths.reserve(_joints.size());
  for (const auto &joint : _joints)
    paths.push_back(joint.path);
  return paths;
}

PH_REGISTRATION {
  // No constructor: a skin comes from a model, never from New.
  PhType<PhSkin3dResource>("Skin3dResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Animation")
      .readonly_property("jointCount", &PhSkin3dResource::getJointCount)
      .readonly_property("jointPaths", &PhSkin3dResource::getJointPaths)
      .meta(PhMeta::Description,
            "Each joint's node path under the skeleton's root, in the order "
            "the mesh's influences count them.");
}
