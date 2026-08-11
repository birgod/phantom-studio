#pragma once

#include "PhApi.hpp"
#include "PhSoundBackend.hpp"
#include <vector>

// A device with no hardware behind it, driven by hand.
//
// Nothing pulls it, so the caller decides when time passes -- which is what
// makes the mixer testable without a sound card, and what an offline render
// would use to run the graph faster than realtime.
class PH_API PhNullSoundDevice : public PhSoundDevice {
private:
  PhSoundFormat _format;
  PhSoundDirection _direction;
  PhSoundCallback *_callback;
  std::vector<float> _buffer;

public:
  PhNullSoundDevice(const PhSoundFormat &format, PhSoundDirection direction,
                    PhSoundCallback *callback);

  bool isOpen() const override { return true; }
  const PhSoundFormat &format() const override { return _format; }

  // Run one callback of `frames`. On a playback device the mixed result stays
  // in buffer() so a caller can assert on it; on a capture device the buffer is
  // what the callback is handed, so fill it first.
  void pump(int frames);

  std::vector<float> &buffer() { return _buffer; }
  const std::vector<float> &buffer() const { return _buffer; }
};

// Backend that opens only null devices. Selected explicitly -- an engine with
// no sound card still defaults to the SDL backend and simply gets no device,
// which is what keeps "is a device open" an honest question.
class PH_API PhNullSoundBackend : public PhSoundBackend {
public:
  static constexpr const char *kName = "null";

  std::string name() const override { return kName; }
  std::string displayName() const override { return "None"; }

  std::unique_ptr<PhSoundDevice>
  openDevice(const PhSoundDeviceDesc &desc) override;
};
