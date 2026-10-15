#include "PhMoveComponentCommand.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhMoveComponentCommand<PhNode3d>>("MoveComponent3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, size_t, size_t>()
      .params({"node", "from", "to"});

  PhType<PhMoveComponentCommand<PhNode2d>>("MoveComponent2dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode2d *, size_t, size_t>()
      .params({"node", "from", "to"});
}
