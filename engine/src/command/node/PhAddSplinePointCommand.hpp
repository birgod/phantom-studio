#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhComponent3d;
class PhNode3d;
class PhObject;

// One more point of a spline (PhSplineComponent3d), as one undoable step: asked
// of the spline, after its last one; asked of a point, after that one. Half way
// to the next one, or as much further on as the last two are apart.
class PH_API PhAddSplinePointCommand : public PhCommand {
public:
  explicit PhAddSplinePointCommand(PhObject *component);
  ~PhAddSplinePointCommand() override;
  // PH_API exports every special member; the unique_ptr can't copy.
  PhAddSplinePointCommand(const PhAddSplinePointCommand &) = delete;
  PhAddSplinePointCommand &operator=(const PhAddSplinePointCommand &) = delete;

  void execute() override;
  void undo() override;
  std::string name() const override { return "Add Spline Point"; }
  std::string whyNot() const override;

  PhNode3d *createdNode() const { return _nodeRef.get(); }

private:
  PhNode3d *splineNode() const;

  PhRef<PhComponent3d> _component;
  std::unique_ptr<PhNode3d> _node; // owned while not in the scene
  PhRef<PhNode3d> _nodeRef;
  PhRef<PhNode3d> _parent;
  size_t _index = 0;
};
