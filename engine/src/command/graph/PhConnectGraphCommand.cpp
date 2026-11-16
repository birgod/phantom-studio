#include "command/graph/PhConnectGraphCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

PH_REGISTRATION {
  PhType<PhConnectGraphCommand>("ConnectGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphPort *, PhGraphPort *, std::string>()
      .params({"graph", "from", "to", "groupId"})
      .defaults({std::string()});
}
