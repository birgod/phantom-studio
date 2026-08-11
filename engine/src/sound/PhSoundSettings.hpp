#pragma once

#include "PhApi.hpp"
#include "PhSettings.hpp"
#include <string>

// Which device the sound comes out of, and how it runs.
//
// Personal, not committed: the machine running a show has different hardware
// from the one the project was authored on, and a device name that travels in
// the project file is wrong on arrival. Runtime, not editor: a headless build
// has to obey it, since that is the machine actually making sound.
//
// Every field is a request. The device may settle on something else, so what
// is running is PhSoundServer::format() -- never these values.
class PH_API PhSoundSettings : public PhSettings {
public:
  // Backend name (PhSdlSoundBackend::kName, or a plugin's). Empty keeps
  // whatever is registered as the default.
  std::string backend;

  // Backend-local device id from enumerateDevices(). Empty = system default.
  std::string outputDevice;

  int sampleRate = 48000;
  int channels = 2;

  // Frames per callback. 0 lets the backend choose. Smaller is lower latency
  // and more risk of dropouts, which is why it is a knob and not a constant --
  // the right answer belongs to the machine, not to us.
  int blockSize = 0;

  void applied() override;
};
