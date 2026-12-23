#pragma once

#include <plugin/PhPlugin.hpp>

// Stream Decks, as devices (PhStreamDeckResource.hpp).
class PhStreamDeckPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhStreamDeckPlugin)
