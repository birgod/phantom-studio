#pragma once

#include "audio/device/PhAudioFormat.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

// One block of a device's audio, as its callback is handed it.
struct PhAudioBlock {
  // What was recorded, interleaved float, `inputChannels` wide. Null on a
  // playback device.
  const float *input = nullptr;
  int inputChannels = 0;
  // Where what is played goes, `outputChannels` wide, silent on arrival. Null
  // on a capture device.
  float *output = nullptr;
  int outputChannels = 0;
  int frames = 0;
  // Set by PhAudioServer on a block it hands an input's listener from the
  // thread that renders the mix, just before that thread renders this many
  // frames: the input is on the mix's own clock, so nothing has to sit
  // between the two. A device never sets it.
  bool withMix = false;
};

// Realtime audio callback. Implemented by whoever opened the device and called
// from the audio thread.
//
// One signature serves every direction: `input` is null on a playback device,
// `output` is null on a capture device, and a duplex device passes both on one
// clock. Two callback types would only push that branch onto every implementor.
class PH_API PhAudioCallback {
public:
  virtual ~PhAudioCallback() = default;

  // Audio thread. Must be realtime-safe: no blocking, no allocation, no locks
  // that a non-realtime thread can hold. Must not touch scene objects.
  //
  // The widths arrive with every block rather than being read from the device,
  // because the first block arrives before openDevice() has returned -- before
  // the caller holds a device to ask. A device that settled on fewer channels
  // than were requested would otherwise be written past the end of its buffer
  // for those first blocks.
  virtual void processAudio(const PhAudioBlock &block) = 0;
};

// One device a backend can open. `id` is backend-local and opaque; empty means
// the backend's own default. PhAudioServer hands these out with the backend's
// name in front ("backend:local") and strips it again before a backend sees
// one, so a backend never learns how the whole id is spelled.
//
// The id has to mean the same device on the next run, because it is what a
// settings file keeps. A handle the backend numbered for this process only is
// not an id: saved, it names a different device after a restart, or none.
struct PH_API PhAudioDeviceInfo {
  std::string id;
  std::string name;
  // The most channels the hardware carries, and the rate it runs at natively.
  // 0 when the device takes whatever it is given.
  int channels = 0;
  int sampleRate = 0;
  // The one an empty id opens right now.
  bool isDefault = false;
  // The API the device is reached through ("PulseAudio", "ASIO"), filled in by
  // the server. One interface can be listed by two backends under one name,
  // and this is what tells the entries apart.
  std::string host;
};

struct PhAudioDeviceDesc {
  PhAudioDirection direction = PhAudioDirection::Playback;
  PhAudioFormat format;
  std::string deviceId; // empty -> default
  PhAudioCallback *callback = nullptr;
};

// An open audio stream. Destroying it stops the callback; the callback must
// outlive the device.
class PH_API PhAudioDevice {
public:
  virtual ~PhAudioDevice() = default;

  virtual bool isOpen() const = 0;

  // What the device actually runs at, which may differ from what was asked for.
  // The channel count is that of the direction it was opened for, and of what
  // it plays when that is both.
  virtual const PhAudioFormat &format() const = 0;

  // How wide what it records is. 0 on a device that only plays.
  virtual int inputChannels() const { return 0; }

  // Whether the device has stopped by itself -- unplugged, or taken away by
  // the system -- and has to be opened again to be heard. A device somebody
  // drives by hand is never lost: nothing but its caller decides when it runs.
  virtual bool isLost() const { return false; }

  // Stop calling back, now and for good, without closing. For a device that
  // is lost. Closing one asks the host for something it has already taken
  // away, and some hosts never answer -- so the close is done somewhere that
  // can afford to wait, and this is what makes that safe: once it returns the
  // callback is not running and will not run again, so whatever the callback
  // reads may go while the device lingers.
  virtual void silence() {}

  // Which device this turned out to be. Not necessarily the one asked for: a
  // device that is not attached opens the default instead, so this is the only
  // place that says where the sound is going.
  virtual std::string name() const { return {}; }
};

// `count` channels of a device's block, starting at `first`, into `dst`. What
// the device does not have is silence: an input that names channels 5-6 on a
// machine whose device has two is quiet, not somebody else's channels.
inline void phPickAudioChannels(const float *src, int srcChannels, int first,
                                float *dst, int count, int frames) {
  for (int f = 0; f < frames; ++f)
    for (int c = 0; c < count; ++c) {
      const int from = first + c;
      dst[static_cast<size_t>(f) * count + c] =
          from >= 0 && from < srcChannels
              ? src[static_cast<size_t>(f) * srcChannels + from]
              : 0.0f;
    }
}

// Abstract device layer. Implemented by PhMiniaudioBackend (builtin) and by
// plugins, and registered with PhAudioServer. Not a PhProvider: every one is in
// use at once, and registering opens devices.
//
// The seam is not speculative. ASIO's SDK cannot be shipped inside the engine,
// and on Windows it is the only way many interfaces show more than eight
// outputs as one device, so that driver model needs a second implementation in
// a plugin. The null backend is the other one, and the tests run on it.
class PH_API PhAudioBackend {
public:
  virtual ~PhAudioBackend() = default;

  virtual std::string name() const = 0;
  virtual std::string displayName() const { return name(); }

  // What can be opened in `direction`. For Duplex, the devices that are one
  // device both ways -- the ids openDevice() takes for it.
  virtual std::vector<PhAudioDeviceInfo>
  enumerateDevices(PhAudioDirection direction) const {
    (void)direction;
    return {};
  }

  // Open a stream that calls desc.callback until the device is destroyed.
  // Exactly the device desc.deviceId names, or null: a backend does not pick
  // another one. What to do instead is the server's decision, made in one
  // place for every backend.
  //
  // Duplex opens that one device both ways, and is null when the id is not
  // one device in both directions here -- the server then opens the two
  // directions apart.
  virtual std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) = 0;

  // Show the driver's own settings window for a device, where the driver
  // model has one (ASIO: buffer size and clock source are set there and
  // nowhere else). False when there is none to show.
  virtual bool showControlPanel(const std::string &deviceId) {
    (void)deviceId;
    return false;
  }
};
