#pragma once

#include "audio/device/PhAudioOutputLink.hpp"
#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// Which device the sound comes out of, and how it runs.
//
// Personal, not committed: the machine running a show has different hardware
// from the one the project was authored on, and a device name that travels in
// the project file is wrong on arrival. Runtime, not editor: a headless build
// has to obey it, since that is the machine actually making sound.
//
// Every field is a request. The device may settle on something else, so what
// is running is PhAudioServer::format() -- never these values.
class PH_API PhAudioSettings : public PhSettings {
public:
  // A device id from PhAudioServer::getDevices() ("backend:local"), which says
  // which backend as well as which device. Empty = system default. An id
  // rather than a name or an index: it has to name the same device after a
  // restart.
  std::string outputDevice;

  int sampleRate = 48000;
  // How wide the mix is. It lands on the device's first channels and is never
  // wider than the device, so asking for 8 on a stereo card mixes 2. 0 takes
  // every channel the device has.
  int channels = 2;

  // Which device each of the project's other outputs is on this machine
  // (PhAudioMixSettings::outputs names them). The main output's is
  // `outputDevice` above. An output with no entry here is not opened.
  std::vector<PhAudioOutputBinding> outputs;

  // Which device each input is on this machine, by the microphone asset's id.
  // An input with no entry here is the default recording device.
  std::vector<PhAudioInputBinding> inputs;

  // Frames per callback. 0 lets the backend choose. Smaller is lower latency
  // and more risk of dropouts, which is why it is a knob and not a constant --
  // the right answer belongs to the machine, not to us.
  int blockSize = 0;

  void applied() override;

  // The device this machine has input `input` (a microphone asset's id) on;
  // empty is the default recording device.
  static std::string inputDevice(const std::string &input);
  // Says so, applies it and keeps it with this machine's settings -- never
  // the project's. Empty takes back what was said.
  static void setInputDevice(const std::string &input,
                             const std::string &device);
};
