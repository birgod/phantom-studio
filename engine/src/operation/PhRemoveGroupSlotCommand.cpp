#include "PhRemoveGroupSlotCommand.hpp"

#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGroupSlotCommand>("RemoveGroupSlotCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, std::string>()
      .params({"graph", "groupId", "slotId"});
}
