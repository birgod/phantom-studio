#pragma once

#include <plugin/PhPlugin.hpp>

// SoundFonts as assets (PhSoundFontResource.hpp) and the node that plays them
// (PhSoundFontPlayerNode.hpp).
class PhSoundFontPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhSoundFontPlugin)
