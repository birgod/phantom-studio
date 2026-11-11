#include "PhCreateNodeCommand.hpp"

#include "PhLayer.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhCreateNodeCommand<PhNode3d>>("CreateNode3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, std::string, size_t>()
      .params({"parent", "name", "insertIndex"})
      .defaults({static_cast<size_t>(SIZE_MAX)});

  PhType<PhCreateNodeCommand<PhLayer>>("CreateLayerCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhLayer *, std::string, size_t>()
      .params({"parent", "name", "insertIndex"})
      .defaults({static_cast<size_t>(SIZE_MAX)});
}
