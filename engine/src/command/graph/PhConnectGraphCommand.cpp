#include "command/graph/PhConnectGraphCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhConnectGraphCommand>("ConnectGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraph *, PhGraphPort *, PhGraphPort *, std::string>()
      .params({"graph", "from", "to", "groupId"})
      .defaults({std::string()});
}
