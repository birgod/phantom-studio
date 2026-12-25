#pragma once

#include "math/PhTransform.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhSceneNode.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

class PhComponent3d;

class PH_API PhNode3d : public PhSceneNodeOf<PhNode3d, PhComponent3d> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  bool acceptsComponent(const PhComponent &component) const override;
  bool acceptsChild(const PhSceneNode &child) const override;
  std::unique_ptr<PhSceneNode> makeNode(const std::string &name) const override;
  void moveKeepingPlace(PhSceneNode &parent, size_t index) override;

protected:
  std::shared_ptr<PhComponent>
  makeComponent(const std::string &typeName) const override;
  bool coversTransformProperty(std::string_view name) const override {
    return isTransformProperty(name);
  }
  void onParentChanged() override;

public:
  PhNode3d();
  explicit PhNode3d(const std::string &name);
  ~PhNode3d() override;

  // The saved pose in place of the live one (see savedPose).
  void writeSavedState(PhArchive &node,
                       const PhArchiveRefResolver &refs) const override;

  PhTransformf &transform();
  const PhTransformf &transform() const;

  // What a save writes in place of where the node is now, while something
  // running poses it: a robot's joint, whose zero is what the scene holds and
  // whose angle right now is only what its servo says. Not saved itself; null
  // when the node is saved as it stands.
  const PhTransformf *savedPose() const;
  void setSavedPose(const PhTransformf &pose);
  void clearSavedPose();
  // A hold on the pose as it stands, for what lays poses over the node
  // (PhPoseOverride3d): the first hold takes it as the saved pose, which
  // stays while any hold is kept, whatever is laid over it; the last let go
  // clears it again.
  void holdSavedPose();
  void dropSavedPose();

  // The Euler angles (degrees, PhQuaternionf::toEulerYXZ order) the rotation
  // was last typed as. Display only, saved with the scene: a rotation has more
  // than one Euler triple, and this says which one to show -- Y 180 stays Y
  // 180, not X 180 Z 180, and 270 stays 270. Nothing keeps it in step with
  // the rotation; a reader shows it while it still makes the rotation, and
  // the triple nearest it once it does not.
  const PhVector3f &eulerHint() const;
  void setEulerHint(const PhVector3f &degrees);
  // The rotation as the editor shows it, in degrees: the hint while it still
  // makes the rotation, else the triple nearest it. Setting it sets the
  // rotation and keeps the angles as the hint, so what was typed stays shown.
  PhVector3f eulerAngles() const;
  void setEulerAngles(const PhVector3f &degrees);

  PhNode3d *createChild(const std::string &name = "Node");

  // The properties the transform lock covers.
  static bool isTransformProperty(std::string_view name);

  // Bits: a camera shows it, and a light reaches it, whose mask has one of them
  // (PhCameraComponent3d::cullingMask, PhLightSource3d::affects). 0 for those
  // of the node it is under; the topmost has the first.
  void setLayer(uint32_t layer);
  uint32_t layer() const;
  // Never 0.
  uint32_t shownLayers() const;

  PhMatrix4f worldMatrix() const;

  // A world-space direction expressed in the space this node's own transform is
  // stated in (its parent's). Anything computed in world space -- a gizmo drag
  // along a global axis, a physics write-back -- has to come back through this
  // before it is written to the local transform, or a rotated ancestor sends it
  // off along the wrong axis.
  PhVector3f worldDirectionToParent(const PhVector3f &worldDirection) const;

  void destroyLater();
  bool isDestroyPending() const;
};
