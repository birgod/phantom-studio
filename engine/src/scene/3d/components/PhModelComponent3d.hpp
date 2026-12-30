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
#include <string>
#include <utility>
#include <vector>

class PhMaterial3dResource;
class PhNode3d;
class PhSceneContainer3dResource;

// An imported model used as one part: its node is the model's root, and what
// the file puts on it and under it is made from the asset -- not saved with the
// scene -- and made again when the asset is another: read again, scaled, with
// its empty nodes folded.
//
// A person sees one node, or all of them (setShowParts): what is then made
// otherwise of one, and what is put on it, a sword in a hand, is saved with
// this component by the part's path in the model, and is on it again when the
// model was made again. A part that is gone from the file leaves what was for
// it waiting, and status() says so. The parts themselves are the file's: none
// is named, moved to another or taken away here.
//
// What makes the model move is on the node as any component, the scene's own to
// set: its animations, its physics world, a VRM's humanoid. They name the nodes
// below by path, so they go on with what is made anew.
class PH_API PhModelComponent3d : public PhComponent3d, public PhPartHolder {
public:
  PhModelComponent3d();
  ~PhModelComponent3d() override;

  // It draws nothing itself: what is under its node does.
  bool drawsInPass(PhRender3dPass) const override { return false; }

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
  // Whether a person sees the nodes it is made of, and picks one of them.
  bool showParts() const;
  void setShowParts(bool show);
  PhDiagnostic status() const;

  // The one that made `part`; null for a node no model made.
  static PhModelComponent3d *of(const PhSceneNode &part);
  // Whether something is another on that part than in the file, or on any for
  // null: a value, not what was put on it.
  bool isChanged(const PhSceneNode *part = nullptr) const;
  // Makes it as the file has it, or all of them and what waits for one that is
  // gone. What was put on a part stays there.
  void resetParts(const PhSceneNode *part = nullptr);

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

  void expectEdits() override;
  bool madeNode(const PhSceneNode &child) const override;
  void preparePart() override;
  void letPartGo() override;
  void takePartBack() override;
  void markParts() override;
  PhArchive saveParts(const PhArchiveRefResolver &refs) const override;
  void loadParts(const PhArchive *parts,
                 const PhArchiveRefResolver &refs) override;
  bool savesNode(const PhSceneNode &child) const override;
  std::vector<std::pair<std::string, std::string>> madePlaces() const override;

  void onLoad() override;
  void onStart() override;
  void onStop() override;
  void onUpdateContent() override;

protected:
  void onOwnerChanged() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
