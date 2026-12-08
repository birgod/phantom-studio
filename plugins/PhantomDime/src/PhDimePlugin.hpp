#pragma once

#include "core/PhObject.hpp"
#include "plugin/PhPlugin.hpp"

// PhantomDime: DXF drawings through the dime library. Mapping the module
// registers PhDimeCodec, which PhSceneContainer3dResource picks up by its
// extension, so the plugin object itself has nothing to do.
class PhDimePlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override { return true; }
  void finalize() override {}
};
