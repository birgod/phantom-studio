#pragma once

#include "command/PhCommand.hpp"
#include "command/node/PhInsertNodeCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/3d/PhNode3d.hpp"

#include <memory>
#include <string>

// Puts an asset in a 3D scene under `parent`, as dropping it there does: a
// model becomes its node tree (skin, animation and all), a prefab its nodes, a
// MuJoCo file what its importer makes (PhDropServer decides). The asset is
// named by its path -- the .asset, or the file it imports -- or by its id.
//
// Made on first execute (where the scene's thread is), then inserted and taken
// out again like any node (PhInsertNodeCommand).
class PH_API PhInstantiateAsset3dCommand : public PhCommand {
  PhRef<PhNode3d> _parent;
  std::string _asset;
  std::unique_ptr<PhInsertNodeCommand> _insert;
  std::string _label;

public:
  PhInstantiateAsset3dCommand(PhNode3d *parent, std::string asset);
  ~PhInstantiateAsset3dCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override;

  // What was made; null before execute, or when the asset made nothing.
  PhNode3d *instantiatedNode() const;
};
