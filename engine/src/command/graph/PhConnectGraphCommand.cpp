#include "PhConnectGraphCommand.hpp"

#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhConnectGraphCommand>("ConnectGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphPort *, PhGraphPort *, std::string>()
      .params({"graph", "from", "to", "groupId"})
      .defaults({std::string()});
}
