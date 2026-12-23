#pragma once

#include <plugin/PhPlugin.hpp>

// Brings the engine Audio Units (PhAudioUnitFormat.hpp), one of the kinds of
// audio plugins an Audio Plugin asset can be.
class PhAudioUnitPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhAudioUnitPlugin)
