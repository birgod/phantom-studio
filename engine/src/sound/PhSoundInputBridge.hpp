#pragma once

#include "PhApi.hpp"
#include "PhSoundBackend.hpp"
#include "PhSoundSource.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhSoundServer;

/**
 * @brief Live audio input routed into the output mix
 *
 * Native duplex hands you input and output in one callback on one clock. SDL
 * has no such thing, so the engine bridges two devices: the capture callback
 * fills a ring, the output mix drains it. That is what `adc~ -> dac~` costs
 * without duplex, and it costs exactly two things.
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
class PH_API PhSoundInputBridge : public PhSoundSource, public PhSoundCallback {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSoundInputBridge();
  ~PhSoundInputBridge() override;

  PhSoundInputBridge(const PhSoundInputBridge &) = delete;
  PhSoundInputBridge &operator=(const PhSoundInputBridge &) = delete;

  // Open a capture device on the server's backend at the server's format and
  // register as a source, so what comes in reaches the output. Idempotent.
  bool open(PhSoundServer &server, const std::string &deviceId = {});
  void close();
  bool isOpen() const;

  // The open capture device, or null. Read-only access for whoever needs to
  // ask what is actually running.
  PhSoundDevice *getInputDevice() const;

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

  // ── PhSoundCallback (capture thread) ──────────────────────────────────────
  void processAudio(const float *input, float *output, int frames) override;

  // ── PhSoundSource (output thread) ─────────────────────────────────────────
  int read(float *out, int frames, int channels) override;
};
