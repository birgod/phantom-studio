#include "command/graph/PhDisconnectGraphCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphScene.hpp"

PH_REGISTRATION {
  PhType<PhDisconnectGraphCommand>("DisconnectGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphConnection *, std::string>()
      .params({"graph", "connection", "groupId"})
      .defaults({std::string()});
}
