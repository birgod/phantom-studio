#pragma once

#include "audio/device/PhAudioBackend.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Which device plays a second output on this machine.
//
// The project says a show has a "Monitors" output and what is patched to it;
// which sound card that is here is true of one computer, like the main
// output's device, and is kept with the machine.
struct PH_API PhAudioOutputBinding {
  // The output's name, as the project declares it.
  std::string output;
  // A device id from PhAudioServer::getDevices(). Empty leaves the output
  // unpatched on this machine: it is not opened, and nothing is sent to it.
  std::string device;

  bool operator==(const PhAudioOutputBinding &) const = default;
};

// One output as it stands on this machine right now. The main output first,
// under the empty name.
struct PH_API PhAudioOutputInfo {
  std::string name;
  // The device this machine was told to use, and the one that is open. They
  // differ when the first is not attached: the main output is then on the
  // default device, and any other output is not open at all.
  std::string wanted;
  std::string device;
  // How many channels the open device has, which is what a route counts into.
  // 0 when it is not open.
  int channels = 0;
  // How many it records, when it is open both ways: an input is patched to
  // this same device, and arrives on this output's stream. 0 otherwise.
  int inputChannels = 0;
  bool open = false;
};

// Which device an input is on this machine. An input is the project's -- a
// microphone asset, which says which channels of its device it is -- and the
// device is the machine's, kept apart for the reason an output's is.
struct PH_API PhAudioInputBinding {
  // The input: its microphone asset's id.
  std::string input;
  // A device id from PhAudioServer::getDevices(). Empty is the default
  // recording device.
  std::string device;

  bool operator==(const PhAudioInputBinding &) const = default;
};

// One input as it stands on this machine right now.
struct PH_API PhAudioInputInfo {
  std::string input;
  // The device this machine was told to use (empty = the default), and the
  // one that is open. Not open when the first is not attached -- or when
  // nothing is listening, since a device nobody listens to is not held.
  std::string wanted;
  std::string device;
  int channels = 0;
  bool open = false;
  // The device is also an output and is open both ways: the input arrives on
  // that output's stream rather than one of its own. On the main output that
  // is the mix's clock, with nothing buffered in between.
  bool duplex = false;
  bool listening = false;
};

/**
 * @brief A second output device, fed from the mix across two clocks
 *
 * The mix is rendered on one clock -- the main output's -- and a second
 * device runs on its own. So the mix is not rendered for it again (its
 * sources are pull-based; reading them twice consumes them twice). What it is
 * sent is written once, by whatever renders the mix, into a ring, and the
 * device reads that ring at its own pace with the drift taken up
 * (PhAudioClockBridge).
 *
 * Which is why channels that have to stay sample-aligned belong on one
 * device: across two, they are a buffer apart and that buffer breathes.
 */
class PH_API PhAudioOutputLink : public PhAudioCallback {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioOutputLink();
  ~PhAudioOutputLink() override;

  PhAudioOutputLink(const PhAudioOutputLink &) = delete;
  PhAudioOutputLink &operator=(const PhAudioOutputLink &) = delete;

  // Control thread. Take the device that was opened with this as its
  // callback, and shape the ring after it. Until this is called the callback
  // plays silence: the device starts calling back before anyone can ask it how
  // wide it is.
  void attach(std::unique_ptr<PhAudioDevice> device);

  PhAudioDevice *device() const;
  // Give the device up, silenced: for a link whose device is lost, so that
  // the link can go at once while the device is closed out of the way.
  std::unique_ptr<PhAudioDevice> releaseDevice();
  // The device's width, which is the width write() takes. 0 before attach().
  int channels() const;
  bool isLost() const;

  // Control thread. Who is handed what the device records, when it was opened
  // both ways: the inputs of an interface that is also an output are that one
  // stream's, since a driver that gives itself to one client cannot be opened
  // again to record. Null stops it, and returns once nothing is being handed.
  void setInput(PhAudioCallback *input);
  // How wide what it records is. 0 for a device that only plays.
  int inputChannels() const;

  // What is being sent, measured as it is written.
  PhAudioMeter &meter();

  // Seconds the device runs behind the mix, and what drift correction is doing
  // about the two clocks.
  double latency() const;
  double readRatio() const;

  // Mix thread. Interleaved frames at channels().
  void write(const float *frames, int frameCount);

  // ── PhAudioCallback (the device's thread) ─────────────────────────────────
  void processAudio(const PhAudioBlock &block) override;
};
