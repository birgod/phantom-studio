#include "PhEditGroupSlotCommand.hpp"

#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhEditGroupSlotCommand>("EditGroupSlotCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, std::string, std::string,
                   std::string, PhGraphPortKind>()
      .params({"graph", "groupId", "slotId", "name", "dataType", "kind"});
}
