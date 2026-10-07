#pragma once

#include "PhApi.hpp"
#include "PhAudioBackend.hpp"
#include <vector>

// A device with no hardware behind it, driven by hand.
//
// Nothing pulls it, so the caller decides when time passes -- which is what
// makes the mixer testable without a sound card, and what an offline render
// would use to run the graph faster than realtime.
class PH_API PhNullAudioDevice : public PhAudioDevice {
private:
  PhAudioFormat _format;
  PhAudioDirection _direction;
  PhAudioCallback *_callback;
  std::vector<float> _buffer;

public:
  PhNullAudioDevice(const PhAudioFormat &format, PhAudioDirection direction,
                    PhAudioCallback *callback);

  bool isOpen() const override { return true; }
  const PhAudioFormat &format() const override { return _format; }

  // Run one callback of `frames`. On a playback device the mixed result stays
  // in buffer() so a caller can assert on it; on a capture device the buffer is
  // what the callback is handed, so fill it first.
  void pump(int frames);

  std::vector<float> &buffer() { return _buffer; }
  const std::vector<float> &buffer() const { return _buffer; }
};

// Backend that opens only null devices. Selected explicitly -- an engine with
// no sound card still defaults to the builtin backend and simply gets no
// device, which is what keeps "is a device open" an honest question.
class PH_API PhNullAudioBackend : public PhAudioBackend {
public:
  static constexpr const char *kName = "null";

  std::string name() const override { return kName; }
  std::string displayName() const override { return "None"; }

  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) override;
};
