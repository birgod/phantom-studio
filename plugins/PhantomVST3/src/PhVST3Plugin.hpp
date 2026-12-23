#pragma once

#include <plugin/PhPlugin.hpp>

// Brings the engine VST3 (PhVst3Format.hpp), one of the kinds of audio plugins
// an Audio Plugin asset can be.
class PhVST3Plugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhVST3Plugin)
