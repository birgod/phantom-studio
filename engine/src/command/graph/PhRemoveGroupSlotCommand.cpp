#include "command/graph/PhRemoveGroupSlotCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphScene.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGroupSlotCommand>("RemoveGroupSlotCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, std::string>()
      .params({"graph", "groupId", "slotId"});
}
