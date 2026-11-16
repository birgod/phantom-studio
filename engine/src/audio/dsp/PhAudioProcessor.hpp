#pragma once

#include "reflection/PhApi.hpp"

// `sound/` is the device and the server; `audio/` is the material and what is
// done to it, which is where PhAudioBuffer and PhAudioClip already sit. The
// layers only look downwards: `audio/` must not include `sound/`, and neither
// may include a scene node.

// What a processor is told once, before any block arrives.
//
// Input and output channel counts are separate because the interesting things
// are not square: a spatialiser takes one channel and fills a speaker layout,
// a downmix does the reverse. Assuming they match would have meant every such
// processor lying about one of them.
struct PhAudioProcessSetup {
  int sampleRate = 48000;
  int blockSize = 128;
  int inputChannels = 2;
  int outputChannels = 2;
};

/**
 * @brief One block of audio, planar
 *
 * **Planar, not interleaved.** Every DSP and every code generator wants
 * channels apart; the device edge is the single place that interleaves, and it
 * converts once.
 *
 * **Parameters are a flat POD block**, not property calls. The control thread
 * publishes a snapshot, the audio thread reads it, and nothing in between needs
 * to know what the fields mean. That is also what lets a value change without
 * recompiling anything: the chain stays as it is and the numbers move.
 *
 * Both choices exist so this shape crosses a C ABI unchanged:
 *
 *     void ph_audio_process(void *state,
 *                           const float *const *in,  int inCh,
 *                           float *const *out, int outCh,
 *                           int frames,
 *                           const float *params, int paramCount);
 *
 * A Rust processor, a future C++ plugin and gen~'s generated code all implement
 * that one signature, and only plain pointers can mean the same thing to all
 * three. Deciding it now is what keeps those three from each needing their own.
 */
struct PhAudioProcessBlock {
  const float *const *input = nullptr; // `inputChannels` planar buffers
  float *const *output = nullptr;      // `outputChannels` planar buffers
  int inputChannels = 0;
  int outputChannels = 0;
  int frames = 0;                // never more than setup.blockSize
  const float *params = nullptr; // layout is the processor's own; may be null
  int paramCount = 0; // how many are there, so the far side can check
};

/**
 * @brief A unit of signal-rate work
 *
 * Runs on the audio thread inside the device callback. Realtime-safe: no
 * allocation, no locks, no exceptions, and no scene objects -- position and
 * every other authored value reaches it as parameters, sampled at block
 * boundaries by whoever owns it.
 *
 * A processor is not a graph node. Flattening a sub-graph produces one
 * processor from many nodes (that is what gen~ is), so the mapping is a
 * compile, not a translation, and nothing here refers to a node id.
 */
class PH_API PhAudioProcessor {
public:
  virtual ~PhAudioProcessor() = default;

  // Control thread, before the processor is published. Allocate here.
  virtual void prepare(const PhAudioProcessSetup &setup) { (void)setup; }

  // Audio thread.
  virtual void process(const PhAudioProcessBlock &block) = 0;

  // Drop whatever state carries across time (delay lines, filter memory).
  virtual void reset() {}
};
