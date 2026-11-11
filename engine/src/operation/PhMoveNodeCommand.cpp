#include "PhMoveNodeCommand.hpp"

#include "PhLayer.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhMoveNodeCommand<PhNode3d>>("MoveNode3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, PhNode3d *, size_t>()
      .params({"node", "newParent", "newIndex"});

  PhType<PhMoveNodeCommand<PhLayer>>("MoveLayerCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhLayer *, PhLayer *, size_t>()
      .params({"layer", "newParent", "newIndex"});
}
