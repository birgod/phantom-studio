#pragma once

#include "command/PhCommand.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

class PhShapeLayerComponent;
class PhVectorShape2d;

// The path of a Shape was edited: from what it was to what it has now.
//
// Its layer goes along, and nothing looks different for it. A side of the
// layer that the path reached to stays on it, and any other goes out as far as
// the path does. A layer in the middle of which its pivot is has it there again
// where that changes nothing else; otherwise the pivot stays where it is, and
// with it what is under the layer and how it moves.
//
// The layer stays as it is where something goes by its size: an animation or an
// expression of that or of the path (also one this edit begins:
// PhCommandFollower), a layout, a soft edge, or a component that
// is not one of a shape.
class PH_API PhEditPathCommand : public PhCommand {
public:
  // Edits of the same `mergeKey` one after the other are one, unless it is 0.
  PhEditPathCommand(PhShapeLayerComponent &shape, const PhVectorShape2d &before,
                    uint64_t mergeKey = 0);

  void execute() override;
  void undo() override;
  std::string name() const override { return "Edit Path"; }
  void forEachEdit(const EditVisitor &visit) const override;

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;

private:
  std::vector<PhSetPropertyCommand> _changes; // that of the path first
};
