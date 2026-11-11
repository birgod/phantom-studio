#include "PhRemoveComponentCommand.hpp"

#include "PhComponent3d.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveComponentCommand<PhNode3d>>("RemoveComponent3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, size_t>()
      .params({"node", "componentIndex"});

  PhType<PhRemoveComponentCommand<PhLayer>>("RemoveLayerComponentCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhLayer *, size_t>()
      .params({"layer", "componentIndex"});
}
