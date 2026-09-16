#include "PhConnectGraphCommand.hpp"

#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhConnectGraphCommand>("ConnectGraphCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphPort *, PhGraphPort *, std::string>()
      .params({"graph", "from", "to", "groupId"})
      .defaults({std::string()});
}
