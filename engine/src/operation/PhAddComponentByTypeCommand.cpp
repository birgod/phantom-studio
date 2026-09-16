#include "PhAddComponentByTypeCommand.hpp"

#include "PhComponent2d.hpp"
#include "PhComponent3d.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAddComponentByTypeCommand<PhNode3d, PhComponent3d>>(
      "AddComponent3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, std::string>()
      .params({"node", "componentType"});

  PhType<PhAddComponentByTypeCommand<PhNode2d, PhComponent2d>>(
      "AddComponent2dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode2d *, std::string>()
      .params({"node", "componentType"});
}
