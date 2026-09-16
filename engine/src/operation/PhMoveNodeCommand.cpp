#include "PhMoveNodeCommand.hpp"

#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhMoveNodeCommand<PhNode3d>>("MoveNode3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, PhNode3d *, size_t>()
      .params({"node", "newParent", "newIndex"});

  PhType<PhMoveNodeCommand<PhNode2d>>("MoveNode2dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode2d *, PhNode2d *, size_t>()
      .params({"node", "newParent", "newIndex"});
}
