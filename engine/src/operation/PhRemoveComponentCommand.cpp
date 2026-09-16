#include "PhRemoveComponentCommand.hpp"

#include "PhComponent2d.hpp"
#include "PhComponent3d.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveComponentCommand<PhNode3d>>("RemoveComponent3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, size_t>()
      .params({"node", "componentIndex"});

  PhType<PhRemoveComponentCommand<PhNode2d>>("RemoveComponent2dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode2d *, size_t>()
      .params({"node", "componentIndex"});
}
