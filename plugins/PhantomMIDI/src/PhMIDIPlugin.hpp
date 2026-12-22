#pragma once

#include <plugin/PhPlugin.hpp>

// MIDI devices (PhMidiDeviceResource.hpp) and the graph nodes that read and
// play them (PhMidiNodes.hpp).
class PhMIDIPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhMIDIPlugin)
