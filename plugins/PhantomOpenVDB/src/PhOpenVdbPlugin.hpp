#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomOpenVDB: smoke, fire and clouds from .vdb files. Mapping the module
// registers PhOpenVdbCodec, which PhVolumeResource finds by itself
// (PhVolumeCodecs); what is left to do is OpenVDB's own list of the kinds of
// grids there are.
class PhOpenVdbPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
