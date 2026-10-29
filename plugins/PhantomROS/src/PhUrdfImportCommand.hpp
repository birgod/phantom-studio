#pragma once

#include <PhCommand.hpp>
#include <PhRef.hpp>
#include <memory>
#include <string>

class PhNode3d;

// Adds a URDF robot under a parent as one undoable step: what dropping the
// file on the scene does, for a script or an agent to ask for. `path` is an
// asset's (so a saved scene restores the robot) or a file's.
class PhUrdfImportCommand : public PhCommand {
  PhRef<PhNode3d> _parentRef;
  std::string _path;
  bool _fixedBase;
  std::unique_ptr<PhNode3d> _node; // non-null when the command owns the robot
  PhRef<PhNode3d> _nodeRef;        // valid while the robot is alive

public:
  PhUrdfImportCommand(PhNode3d *parent, std::string path,
                      bool fixedBase = true);
  ~PhUrdfImportCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override;

  // The robot's root, once imported; null when the file could not be.
  PhNode3d *importedNode() const;
};
