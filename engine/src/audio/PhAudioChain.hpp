#pragma once

#include "PhApi.hpp"
#include "PhAudioProcessor.hpp"
#include <memory>

/**
 * @brief A flattened, ready-to-run list of processors
 *
 * What a graph compiles to. Max rebuilds its DSP chain when a patch changes;
 * this is that chain, and a chain is immutable once published -- editing means
 * building a new one on the control thread and handing it over
 * (PhAudioHandover), never mutating one the device is running.
 *
 * Serial by construction: processor k reads what k-1 wrote. Real routing
 * (buses, sends, fan-out) is the layer above, and it flattens to this.
 */
class PH_API PhAudioChain {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioChain();
  ~PhAudioChain();

  PhAudioChain(const PhAudioChain &) = delete;
  PhAudioChain &operator=(const PhAudioChain &) = delete;

  // ── Control thread, before publishing ─────────────────────────────────────

  void add(std::unique_ptr<PhAudioProcessor> processor);
  size_t size() const;

  // Allocate the working buffers and tell every processor the format. Must be
  // called before the chain is handed to the audio thread.
  void prepare(const PhAudioProcessSetup &setup);
  const PhAudioProcessSetup &setup() const;

  // ── Audio thread ──────────────────────────────────────────────────────────

  // Deinterleave `io`, run every processor in order, interleave the result
  // back. The device edge is where interleaving lives, and the chain is what
  // sits next to it, so the conversion happens here and nowhere else.
  //
  // Splits into blockSize chunks; a processor is never handed more than it was
  // prepared for. The final chunk may be shorter, which is why blockSize is a
  // ceiling rather than a promise -- guaranteeing an exact block would cost a
  // block of latency, and a processor that truly needs one (an FFT) already
  // carries its own window.
  void processInterleaved(float *io, int channels, int frames);
};
