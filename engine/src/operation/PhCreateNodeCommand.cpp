#include "PhCreateNodeCommand.hpp"

#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhCreateNodeCommand<PhNode3d>>("CreateNode3dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, std::string, size_t>()
      .params({"parent", "name", "insertIndex"})
      .defaults({static_cast<size_t>(SIZE_MAX)});

  PhType<PhCreateNodeCommand<PhNode2d>>("CreateNode2dCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhNode2d *, std::string, size_t>()
      .params({"parent", "name", "insertIndex"})
      .defaults({static_cast<size_t>(SIZE_MAX)});
}
