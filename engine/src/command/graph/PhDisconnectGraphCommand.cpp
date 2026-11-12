#include "PhDisconnectGraphCommand.hpp"

#include "PhGraphConnection.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhDisconnectGraphCommand>("DisconnectGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphConnection *, std::string>()
      .params({"graph", "connection", "groupId"})
      .defaults({std::string()});
}
