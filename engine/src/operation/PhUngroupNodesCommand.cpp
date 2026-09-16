#include "PhUngroupNodesCommand.hpp"

#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhUngroupNodesCommand>("UngroupNodesCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, std::string>()
      .params({"graph", "containerId", "targetId"});
}
