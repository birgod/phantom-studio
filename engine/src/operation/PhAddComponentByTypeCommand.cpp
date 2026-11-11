#include "PhAddComponentByTypeCommand.hpp"

#include "PhComponent3d.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAddComponentByTypeCommand<PhNode3d, PhComponent3d>>(
      "AddComponent3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, std::string>()
      .params({"node", "componentType"});

  PhType<PhAddComponentByTypeCommand<PhLayer, PhLayerComponent>>(
      "AddLayerComponentCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhLayer *, std::string>()
      .params({"layer", "componentType"});
}
