#pragma once

#include <plugin/PhPlugin.hpp>

// Brings the engine CLAP (PhClapFormat.hpp), one of the kinds of audio plugins
// an Audio Plugin asset can be.
class PhCLAPPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhCLAPPlugin)
