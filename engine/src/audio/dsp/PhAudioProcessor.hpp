#pragma once

#include "audio/dsp/PhAudioEvents.hpp"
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
  // Which of how many it is, of what is there once for each note
  // (PhAudioVoicesProcessor): chance is not the same in all of them.
  int voice = 0;
  int voices = 1;
  // For what works on spectra (PhAudioSpectralProcessor): the frames of sound
  // one is of, and those from one to the next. 0 for what works on sound.
  int spectrumSize = 0;
  int spectrumHop = 0;

  // Whether what was made for the one fits the other.
  bool operator==(const PhAudioProcessSetup &other) const {
    return sampleRate == other.sampleRate && blockSize == other.blockSize &&
           inputChannels == other.inputChannels &&
           outputChannels == other.outputChannels;
  }
};

// Which of a block's channels belong to one pin. A processor with several
// signal inputs is given all of them in `input`, one after the other, and this
// says where each begins: a compressor's sidechain is not more channels of
// what it compresses.
struct PhAudioPort {
  int first = 0;
  int channels = 0;
  // False for an input nothing is wired to. Its channels are there and silent.
  bool connected = false;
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

  // The pins the channels above belong to, in the order they were declared.
  // Not part of the C ABI: a processor behind it has one input and one output.
  const PhAudioPort *inputPorts = nullptr;
  const PhAudioPort *outputPorts = nullptr;
  int inputPortCount = 0;
  int outputPortCount = 0;

  // What is played, by event pin, in the order they were declared. The outputs
  // come empty.
  const PhAudioEventList *const *eventInputs = nullptr;
  PhAudioEventList *const *eventOutputs = nullptr;
  int eventInputCount = 0;
  int eventOutputCount = 0;

  // Where the music is at the first frame.
  PhAudioTransport transport;

  // The pin at `index`; one with no channels when there is none.
  PhAudioPort inputPort(int index) const {
    return index >= 0 && index < inputPortCount ? inputPorts[index]
                                                : PhAudioPort{};
  }
  PhAudioPort outputPort(int index) const {
    return index >= 0 && index < outputPortCount ? outputPorts[index]
                                                 : PhAudioPort{};
  }
  // The events at a pin; none when there is no such pin.
  const PhAudioEventList &eventsIn(int index = 0) const {
    static constexpr PhAudioEventList kNone{};
    return index >= 0 && index < eventInputCount ? *eventInputs[index] : kNone;
  }
  PhAudioEventList *eventsOut(int index = 0) const {
    return index >= 0 && index < eventOutputCount ? eventOutputs[index]
                                                  : nullptr;
  }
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

  // Drop whatever state carries across time (delay lines, filter memory). On
  // the audio thread too, by a chain whose processor gave something that is no
  // number: allocates nothing.
  virtual void reset() {}

  // Audio thread, once, before the first block: go on from where `previous`
  // was. It ran the same node in the chain this one replaces, prepared for the
  // same shape, and is not run again. An edit elsewhere in a patch must not
  // restart every oscillator and empty every delay in it.
  //
  // Realtime-safe like process(): exchange what is held, do not copy or
  // allocate. A processor with nothing that carries across time ignores it, and
  // one that finds another type than its own does.
  virtual void takeOver(PhAudioProcessor &previous) { (void)previous; }
};
