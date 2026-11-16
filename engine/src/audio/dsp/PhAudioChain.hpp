#pragma once

#include "audio/dsp/PhAudioParameters.hpp"
#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

/**
 * @brief A flattened, ready-to-run program of processors and signal buffers
 *
 * What a graph compiles to. Max rebuilds its DSP chain when a patch changes;
 * this is that chain, and a chain is immutable once published -- editing means
 * building a new one on the control thread and handing it over
 * (PhAudioHandover), never mutating one the device is running.
 *
 * Not a line. A line cannot express two things heard at once, and squashing a
 * branch into one would be audio that is wrong without looking broken, so the
 * chain is a short program over numbered buffers: clear one, run a processor
 * from one into another, sum one into another. Branching is fan-out (several
 * steps reading the same buffer), joining is summing, and the compiler decides
 * which.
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

  // Reserve a signal buffer of `channels` planar channels. Returns its index;
  // buffers are numbered from 0. Widths differ across a program: a source is
  // one channel, a spatialised bed is as many as the speakers.
  //
  // These are the wires inside one DSP program, not mixer buses -- a
  // PhAudioBus owns a chain, it is not made of them.
  int addBuffer(int channels);
  int bufferCount() const;
  int bufferChannels(int buffer) const;

  // Run `processor` reading `inputBuffer` and writing `outputBuffer`. The two
  // must differ -- a processor that reads while writing the same memory is a
  // bug that only shows on some inputs. `parameters` is handed to the processor
  // each block and may be null; it is what lets a value change without
  // rebuilding the program.
  void
  addProcess(std::unique_ptr<PhAudioProcessor> processor, int inputBuffer,
             int outputBuffer,
             std::shared_ptr<const PhAudioParameters> parameters = nullptr);

  // Add one buffer into another. A single-channel source spreads to every
  // destination channel; otherwise channels pair up in order and any the
  // source does not reach keep what they already had -- this accumulates, so
  // it must not clear what it does not touch.
  void addSum(int sourceBuffer, int destinationBuffer);
  void addClear(int buffer);
  size_t stepCount() const;

  // Where the audio handed to processInterleaved() lands, and which buffer is
  // handed back. -1 for either means the chain ignores what came in, or leaves
  // what was there alone.
  void setInputBuffer(int buffer);
  void setOutputBuffer(int buffer);

  // Allocate the buffers and tell every processor the format. Must be called
  // before the chain is handed to the audio thread.
  void prepare(const PhAudioProcessSetup &setup);
  const PhAudioProcessSetup &setup() const;

  // ── Audio thread ──────────────────────────────────────────────────────────

  // Deinterleave into the input buffer, run the program, interleave the output
  // buffer back. The device edge is where interleaving lives, and the chain is
  // what sits next to it, so the conversion happens here and nowhere else.
  //
  // Splits into blockSize chunks; a processor is never handed more than it was
  // prepared for. The final chunk may be shorter, which is why blockSize is a
  // ceiling rather than a promise -- guaranteeing an exact block would cost a
  // block of latency, and a processor that truly needs one (an FFT) already
  // carries its own window.
  void processInterleaved(float *io, int channels, int frames);
};
