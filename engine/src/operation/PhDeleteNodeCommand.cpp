#include "PhDeleteNodeCommand.hpp"

#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhDeleteNodeCommand<PhNode3d>>("DeleteNode3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *>()
      .params({"node"});

  PhType<PhDeleteNodeCommand<PhNode2d>>("DeleteNode2dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode2d *>()
      .params({"node"});
}
