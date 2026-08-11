#pragma once

#include "PhApi.hpp"
#include "PhAudioFormat.hpp"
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

  // Audio thread. Interleaved float at the device's format. Must be
  // realtime-safe: no blocking, no allocation, no locks that a non-realtime
  // thread can hold. Must not touch scene objects.
  virtual void processAudio(const float *input, float *output, int frames) = 0;
};

// One device a backend can open. `id` is backend-local and opaque; empty means
// the system default.
struct PhAudioDeviceInfo {
  std::string id;
  std::string name;
};

struct PhAudioDeviceDesc {
  PhAudioDirection direction = PhAudioDirection::Playback;
  PhAudioFormat format;
  std::string deviceId; // empty -> system default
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
};

// Abstract device layer. Implemented by PhSdlAudioBackend (builtin) and by
// plugins, and registered with PhAudioServer -- the same shape as
// PhMlBackend/PhMlServer and PhAiProvider/PhAiServer.
//
// The seam is not speculative. SDL cannot reach ASIO (the SDK's license keeps
// it out of a zlib-licensed library) or WASAPI exclusive mode, so Windows
// cannot get pro-audio latency without a second implementation. The null
// backend is the other one, and the tests run on it.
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
  // Null when no device could be opened.
  virtual std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) = 0;
};
