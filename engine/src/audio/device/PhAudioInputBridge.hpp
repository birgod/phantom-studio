#pragma once

#include "PhApi.hpp"
#include "PhAudioBackend.hpp"
#include "PhAudioSource.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhAudioServer;

/**
 * @brief Live audio input routed into the output mix
 *
 * Native duplex hands you input and output in one callback on one clock. The
 * device layer does not open one yet, and two separate devices never can share
 * a clock, so the engine bridges them: the capture callback fills a ring, the
 * output mix drains it. That is what `adc~ -> dac~` costs without duplex, and
 * it costs exactly two things.
 *
 * **A buffer.** The two callbacks fire at unrelated times, so something has to
 * sit between them. That is the latency, and it is a setting rather than a
 * constant because the right answer belongs to the machine.
 *
 * **Drift.** Two crystals never agree. Over an hour one device produces more
 * samples than the other consumes, and the ring drains or overflows -- a click,
 * once, at the worst possible moment. The fix is to read at a rate that follows
 * the fill level: a fraction of a percent, applied continuously and
 * inaudibly, instead of a discontinuity when the buffer finally runs out.
 *
 * A backend with native duplex replaces all of this with nothing, which is the
 * point of measuring it here -- readRatio() says what the two clocks are
 * actually doing.
 */
class PH_API PhAudioInputBridge : public PhAudioSource, public PhAudioCallback {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioInputBridge();
  ~PhAudioInputBridge() override;

  PhAudioInputBridge(const PhAudioInputBridge &) = delete;
  PhAudioInputBridge &operator=(const PhAudioInputBridge &) = delete;

  // Listen to an input and register as a source, so what comes in reaches
  // the mix. `input` names the input (PhAudioServer::addInputListener), and
  // `channels` channels of its device starting at `firstChannel` are what is
  // carried -- an input is some of a device's channels, not the device.
  // Idempotent.
  bool open(PhAudioServer &server, const std::string &input,
            int firstChannel = 0, int channels = 1);
  void close();
  bool isOpen() const;

  // Which mix it is heard on, by name. Empty is the master mix.
  void setBus(const std::string &bus);
  const std::string &bus() const;

  // Seconds currently buffered. Settles near the target.
  double latency() const;
  void setTargetLatency(double seconds);
  double targetLatency() const;

  // What drift correction is doing: 1.0 means the two clocks agree, above 1.0
  // means the input is running fast and the bridge is catching up.
  double readRatio() const;

  // Frames the capture callback could not store because the mix was not
  // draining. Non-zero means the ring is too small or something stalled.
  uint64_t overrunFrames() const;

  // ── PhAudioCallback (capture thread) ──────────────────────────────────────
  void processAudio(const float *input, float *output, int frames,
                    int channels) override;

  // ── PhAudioSource (output thread) ─────────────────────────────────────────
  int read(float *out, int frames, int channels) override;
};
