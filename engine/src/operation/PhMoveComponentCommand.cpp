#include "PhMoveComponentCommand.hpp"
#include "PhComponent3d.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhMoveComponentCommand<PhNode3d>>("MoveComponent3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, size_t, size_t>()
      .params({"node", "from", "to"});

  PhType<PhMoveComponentCommand<PhLayer>>("MoveLayerComponentCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhLayer *, size_t, size_t>()
      .params({"layer", "from", "to"});
}
