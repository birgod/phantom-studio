#pragma once

#include "plugin/PhPlugin.hpp"

// PhantomOpenCASCADE: STEP files as 3D models. Mapping the module registers
// PhStepCodec, which PhSceneContainer3dResource picks up by extension.
class PhOpenCASCADEPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
