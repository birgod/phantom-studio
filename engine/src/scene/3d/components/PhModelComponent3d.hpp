#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhPartHolder.hpp"

#include <cstdint>
#include <memory>
#include <optional>

class PhMaterial3dResource;
class PhNode3d;
class PhSceneContainer3dResource;

// An imported model used as one part: its node is the model's root, and what
// the file puts on it and under it is made from the asset -- not saved with the
// scene, nothing a person picks one of -- and made again when the asset is
// another: read again, scaled, with its empty nodes folded.
//
// What makes the model move is on the node as any component, the scene's own to
// set: its animations, its physics world, a VRM's humanoid. They name the nodes
// below by path, so they go on with what is made anew.
class PH_API PhModelComponent3d : public PhComponent3d, public PhPartHolder {
public:
  PhModelComponent3d();
  ~PhModelComponent3d() override;

  PhRef<PhSceneContainer3dResource> model() const;
  void setModel(PhRef<PhSceneContainer3dResource> model);
  // Which materials are drawn in place of the model's own: the asset's id, by
  // the name the file has for the one it stands in for.
  PhVariant materials() const;
  void setMaterials(const PhVariant &materials);
  // The model's own: a list of {name, label, type, description, empty}.
  PhVariant materialSlots() const;
  // The asset's scale the node's own has in it: when that is another, the node
  // is scaled by as much.
  float modelScale() const;
  void setModelScale(float scale);
  PhDiagnostic status() const;

  // A node that is the model, with all that makes it move; null for one that
  // has nothing in it.
  static std::unique_ptr<PhNode3d>
  place(std::shared_ptr<PhSceneContainer3dResource> model);
  // The one that made what draws; null for none.
  static PhModelComponent3d *madeBy(const PhComponent3d &drawer);
  // materials() with `material` for the one `drawer` has in that slot, or for
  // every one it has.
  PhVariant materialsWith(const PhMaterial3dResource &material,
                          const PhComponent3d &drawer,
                          std::optional<uint32_t> slot) const;

  bool madeNode(const PhSceneNode &child) const override;
  void preparePart() override;
  void letPartGo() override;
  void takePartBack() override;

  void onLoad() override;
  void onStop() override;
  void onUpdateContent() override;

protected:
  void onOwnerChanged() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
