#include "PhDeleteNodeCommand.hpp"

#include "PhLayer.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhDeleteNodeCommand<PhNode3d>>("DeleteNode3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *>()
      .params({"node"});

  PhType<PhDeleteNodeCommand<PhLayer>>("DeleteLayerCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhLayer *>()
      .params({"layer"});
}
