#pragma once

#include "audio/dsp/PhAudioParameters.hpp"
#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

/**
 * @brief A flattened, ready-to-run program of processors and signal buffers
 *
 * What a graph compiles to. Max rebuilds its DSP chain when a patch changes;
 * this is that chain, and a chain is immutable once published -- editing means
 * building a new one on the control thread and handing it over
 * (PhAudioProgram), never mutating one the device is running.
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
  // And one for events (PhAudioEventList), numbered apart. It is written by one
  // processor.
  int addEventBuffer();

  // These are the wires inside one DSP program, not mixer buses -- a
  // PhAudioBus is what a chain plays on, it is not made of them.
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

  // One pin's buffer. An input nothing is wired to reads a silent one and says
  // so.
  struct Port {
    int buffer = -1;
    bool connected = true;
  };
  // The event buffers of a processor's event pins: any number may play into one
  // input, and it is given them in the order they happen.
  struct Events {
    std::vector<std::vector<int>> inputs;
    std::vector<int> outputs;
  };
  // The same for a processor with any number of pins: each input is a buffer of
  // its own and reaches it apart from the others (PhAudioPort).
  //
  // `key` names what the step is -- the node it was made from -- so that the
  // same one is found again in the chain that replaces this. 0 is nobody.
  //
  // `late` is by how many frames what reaches it is behind the music: it is
  // told where the music was then.
  void addProcess(std::unique_ptr<PhAudioProcessor> processor,
                  std::vector<Port> inputs, std::vector<int> outputs,
                  std::shared_ptr<const PhAudioParameters> parameters = nullptr,
                  uint64_t key = 0, Events events = {}, int late = 0);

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
  // Whether it works on what it is given. One that does replaces it with what
  // it made of it; one that does not has a sound of its own, to be added.
  bool takesInput() const;
  // Whether the output is added to the input rather than put in its place: of
  // a patch that only listens to what comes in, and plays something else.
  void setAddsToInput(bool adds);

  // The ends of a chain that is a part of another: by pin, the buffers that
  // what comes in lands in, and those that go out. No step writes the first.
  struct Edge {
    std::vector<int> inputs;
    std::vector<int> outputs;
    std::vector<int> eventInputs;
    std::vector<std::vector<int>> eventOutputs; // any number play into one
  };
  void setEdge(Edge edge);
  const Edge &edge() const;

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
  //
  // False when the audio was left as it was: there is no program, or it was
  // compiled for another width.
  //
  // `transport` is where the music is at the first frame.
  bool processInterleaved(float *io, int channels, int frames,
                          const PhAudioTransport &transport = {});

  // Runs one block, no longer than it was prepared for, between the pins of
  // `block` and the edge. What it gives is added to what the outputs have.
  // Returns the highest sample of it.
  float processBlock(const PhAudioProcessBlock &block);

  // Each step goes on from where the step of the same key in `previous`, which
  // is not run again, was. Before the first block. One that other nodes play
  // into now is told to let every note go: whoever would have, may be gone.
  void takeOver(PhAudioChain &previous);
};
