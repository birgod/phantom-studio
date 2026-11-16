#include "command/graph/PhCreateGraphNodeCommand.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhCreateGraphNodeCommand>("CreateGraphNodeCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, float, float, std::string>()
      .params({"graph", "nodeType", "x", "y", "groupId"})
      .defaults({0.0f, 0.0f, std::string()});
}
