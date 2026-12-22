#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

/**
 * @brief The C ABI a processor written outside C++ implements
 *
 * The signature PhAudioProcessBlock exists to make possible, spelled out.
 * Plain pointers and integers, nothing owned across the line, no C++ types --
 * a Rust cdylib, a plugin built by another compiler, and gen~'s generated code
 * all reach the audio thread through this and nothing here knows which is on
 * the other side.
 *
 * `state` is opaque on this side. It is whatever the implementation made in
 * create() and gives back in destroy(), and the engine never looks into it --
 * which is what lets the other side own its memory in its own way.
 */
extern "C" {

// Make a processor's state for the shape it will run at. Null means it could
// not, and nothing further is called.
//
// `context` is whatever the far side needs to know which of its things to
// build -- a class name for a script library, nothing at all for a plugin that
// exports one processor. It is opaque here and must outlive the api.
using PhAudioCreateFn = void *(*)(void *context, int sampleRate, int blockSize,
                                  int inputChannels, int outputChannels);
using PhAudioDestroyFn = void (*)(void *state);

// Control thread. Told again whenever the shape changes.
using PhAudioPrepareFn = void (*)(void *state, int sampleRate, int blockSize,
                                  int inputChannels, int outputChannels);

// Audio thread. Realtime-safe on the far side too: the boundary does not make
// an allocating implementation safe, it only makes it reachable.
using PhAudioProcessFn = void (*)(void *state, const float *const *input,
                                  int inputChannels, float *const *output,
                                  int outputChannels, int frames,
                                  const float *params, int paramCount);

using PhAudioResetFn = void (*)(void *state);
}

// What a foreign implementation supplies. Only create, destroy and process are
// required; a processor with no memory of its own has nothing to prepare or
// reset and may leave those null.
struct PhAudioNativeProcessorApi {
  void *context = nullptr;
  PhAudioCreateFn create = nullptr;
  PhAudioDestroyFn destroy = nullptr;
  PhAudioProcessFn process = nullptr;
  PhAudioPrepareFn prepare = nullptr;
  PhAudioResetFn reset = nullptr;

  bool isComplete() const { return create && destroy && process; }
};

/**
 * @brief A processor whose work happens on the far side of the C ABI
 *
 * Holds the function pointers and the opaque state, and does nothing else.
 * The pointers are captured when it is built, so a library replaced later
 * cannot pull the ground out from under a chain the device is running -- the
 * chain is swapped instead, which is the same rule everything else here
 * follows.
 */
class PH_API PhAudioNativeProcessor : public PhAudioProcessor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhAudioNativeProcessor(const PhAudioNativeProcessorApi &api);
  ~PhAudioNativeProcessor() override;

  PhAudioNativeProcessor(const PhAudioNativeProcessor &) = delete;
  PhAudioNativeProcessor &operator=(const PhAudioNativeProcessor &) = delete;

  // False when the api was incomplete or create() refused. Such a processor
  // passes its input through rather than producing silence: a chain is easier
  // to debug when one broken step is quiet than when the whole thing is.
  bool isValid() const;

  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void reset() override;
  void takeOver(PhAudioProcessor &previous) override;
};
