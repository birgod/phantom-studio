#pragma once

#include "PhApi.hpp"
#include "PhSoundFormat.hpp"
#include <memory>
#include <string>
#include <vector>

// Realtime audio callback. Implemented by whoever opened the device and called
// from the audio thread.
//
// One signature serves every direction: `input` is null on a playback device,
// `output` is null on a capture device, and a duplex device passes both on one
// clock. Two callback types would only push that branch onto every implementor.
class PH_API PhSoundCallback {
public:
  virtual ~PhSoundCallback() = default;

  // Audio thread. Interleaved float at the device's format. Must be
  // realtime-safe: no blocking, no allocation, no locks that a non-realtime
  // thread can hold. Must not touch scene objects.
  virtual void processAudio(const float *input, float *output, int frames) = 0;
};

// One device a backend can open. `id` is backend-local and opaque; empty means
// the system default.
struct PhSoundDeviceInfo {
  std::string id;
  std::string name;
};

struct PhSoundDeviceDesc {
  PhSoundDirection direction = PhSoundDirection::Playback;
  PhSoundFormat format;
  std::string deviceId; // empty -> system default
  PhSoundCallback *callback = nullptr;
};

// An open audio stream. Destroying it stops the callback; the callback must
// outlive the device.
class PH_API PhSoundDevice {
public:
  virtual ~PhSoundDevice() = default;

  virtual bool isOpen() const = 0;

  // What the device actually runs at, which may differ from what was asked for.
  virtual const PhSoundFormat &format() const = 0;
};

// Abstract device layer. Implemented by PhSdlSoundBackend (builtin) and by
// plugins, and registered with PhSoundServer -- the same shape as
// PhMlBackend/PhMlServer and PhAiProvider/PhAiServer.
//
// The seam is not speculative. SDL cannot reach ASIO (the SDK's license keeps
// it out of a zlib-licensed library) or WASAPI exclusive mode, so Windows
// cannot get pro-audio latency without a second implementation. The null
// backend is the other one, and the tests run on it.
class PH_API PhSoundBackend {
public:
  virtual ~PhSoundBackend() = default;

  virtual std::string name() const = 0;
  virtual std::string displayName() const { return name(); }

  virtual std::vector<PhSoundDeviceInfo>
  enumerateDevices(PhSoundDirection direction) const {
    (void)direction;
    return {};
  }

  // Open a stream that calls desc.callback until the device is destroyed.
  // Null when no device could be opened.
  virtual std::unique_ptr<PhSoundDevice>
  openDevice(const PhSoundDeviceDesc &desc) = 0;
};
