#pragma once

#include "PhApi.hpp"
#include "PhAudioFormat.hpp"
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

// Realtime audio callback. Implemented by whoever opened the device and called
// from the audio thread.
//
// One signature serves every direction: `input` is null on a playback device,
// `output` is null on a capture device, and a duplex device passes both on one
// clock. Two callback types would only push that branch onto every implementor.
class PH_API PhAudioCallback {
public:
  virtual ~PhAudioCallback() = default;

  // Audio thread. Interleaved float, `channels` wide. Must be realtime-safe:
  // no blocking, no allocation, no locks that a non-realtime thread can hold.
  // Must not touch scene objects.
  //
  // The width arrives with every block rather than being read from
  // PhAudioDevice::format(), because the first block arrives before
  // openDevice() has returned -- before the caller holds a device to ask. A
  // device that settled on fewer channels than were requested would otherwise
  // be written past the end of its buffer for those first blocks.
  virtual void processAudio(const float *input, float *output, int frames,
                            int channels) = 0;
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
  virtual const PhAudioFormat &format() const = 0;

  // Which device this turned out to be. Not necessarily the one asked for: a
  // device that is not attached opens the default instead, so this is the only
  // place that says where the sound is going.
  virtual std::string name() const { return {}; }
};

// Channel i to channel i, for as many as both sides have. What `dst` has
// beyond that is left as it was -- silence, on a device -- and what `src` has
// beyond that is dropped.
//
// The device edge maps this way and no other: a mix narrower than the hardware
// lands on its first outputs, and nothing is folded or spread to make the
// counts agree. Downmixing is a decision about the content, and the device
// layer does not know the content.
inline void phCopyAudioChannels(const float *src, int srcChannels, float *dst,
                                int dstChannels, int frames) {
  if (!src || !dst || srcChannels <= 0 || dstChannels <= 0)
    return;
  const int shared = srcChannels < dstChannels ? srcChannels : dstChannels;
  for (int f = 0; f < frames; ++f)
    for (int c = 0; c < shared; ++c)
      dst[static_cast<size_t>(f) * dstChannels + c] =
          src[static_cast<size_t>(f) * srcChannels + c];
}

// Abstract device layer. Implemented by PhMiniaudioBackend (builtin) and by
// plugins, and registered with PhAudioServer -- the same shape as
// PhMlBackend/PhMlServer and PhAiProvider/PhAiServer.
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

  virtual std::vector<PhAudioDeviceInfo>
  enumerateDevices(PhAudioDirection direction) const {
    (void)direction;
    return {};
  }

  // Open a stream that calls desc.callback until the device is destroyed.
  // Exactly the device desc.deviceId names, or null: a backend does not pick
  // another one. What to do instead is the server's decision, made in one
  // place for every backend.
  virtual std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) = 0;
};
