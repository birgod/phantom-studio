#include "command/graph/PhEditGroupSlotCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

PH_REGISTRATION {
  PhType<PhEditGroupSlotCommand>("EditGroupSlotCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, std::string, std::string,
                   std::string, PhGraphPortKind>()
      .params({"graph", "groupId", "slotId", "name", "dataType", "kind"});
}
