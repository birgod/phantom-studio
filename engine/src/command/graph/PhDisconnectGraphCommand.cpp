#include "command/graph/PhDisconnectGraphCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphConnection.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhDisconnectGraphCommand>("DisconnectGraphCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, PhGraphConnection *, std::string>()
      .params({"graph", "connection", "groupId"})
      .defaults({std::string()});
}
