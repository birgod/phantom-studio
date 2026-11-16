#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <string>
#include <vector>

// What deforms a skinned mesh: its joints, each named by its node path under
// the skeleton's root ("Armature/Hips/Spine"), and where each was when the mesh
// was bound to it -- the inverse of the joint's matrix in the root's space.
//
// Joints are named by path rather than held by id so that one skin serves every
// copy of the model, a prefab included; PhSkinComponent3d finds them under the
// root it is given. An imported model makes these and makes them again from
// its file each time it opens, so a skin is never saved.
class PH_API PhSkin3dResource : public PhResource {
public:
  struct Joint {
    std::string path;
    PhMatrix4f inverseBind = PhMatrix4f::Identity();
  };

  PhSkin3dResource() = default;

  const std::vector<Joint> &joints() const { return _joints; }
  void setJoints(std::vector<Joint> joints);

  size_t getJointCount() const { return _joints.size(); }
  std::vector<std::string> getJointPaths() const;

private:
  std::vector<Joint> _joints;
};
