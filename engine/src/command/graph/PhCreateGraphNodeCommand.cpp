#include "command/graph/PhCreateGraphNodeCommand.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhCreateGraphNodeCommand>("CreateGraphNodeCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, std::string, float, float, std::string>()
      .params({"graph", "nodeType", "x", "y", "groupId"})
      .defaults({0.0f, 0.0f, std::string()});
}
