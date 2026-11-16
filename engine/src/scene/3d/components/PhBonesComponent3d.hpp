#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

// Shows the skeleton under its node in the editor -- an octahedron down each
// bone (thick at the parent's end, turned with its roll), a dot at each joint
// -- and makes it something to click. A figure with no mesh
// (a BVH, a device's body) is otherwise invisible; one with a mesh shows its
// bones through it. Leaves that only hold a mesh are not bones.
//
// Editor only: nothing is drawn in a running scene's own view or an output.
class PH_API PhBonesComponent3d : public PhComponent3d {
public:
  PhBonesComponent3d() = default;

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;
};
