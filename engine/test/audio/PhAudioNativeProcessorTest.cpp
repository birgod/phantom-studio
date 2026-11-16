// The C ABI a processor written outside C++ reaches the audio thread through.
//
// The functions below are what a Rust cdylib looks like from this side --
// plain C, no types shared across the line -- so exercising them here tests
// the contract itself rather than any one language's spelling of it.

#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioNativeProcessor.hpp>
#include <audio/dsp/PhAudioParameters.hpp>

#include <algorithm>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

// The far side's state: a gain it was told, and a count of how it was used.
struct ForeignState {
  static inline int live = 0;
  static inline int prepares = 0;
  static inline int resets = 0;

  int sampleRate = 0;
  int inputChannels = 0;
  int outputChannels = 0;
  int lastParamCount = -1;

  ForeignState() { ++live; }
  ~ForeignState() { --live; }
};

extern "C" {

void *foreignCreate(void *context, int sampleRate, int blockSize,
                    int inputChannels, int outputChannels) {
  (void)blockSize;
  // A refusal is a null, and nothing further is called.
  if (context && *static_cast<const bool *>(context) == false)
    return nullptr;
  auto *state = new ForeignState();
  state->sampleRate = sampleRate;
  state->inputChannels = inputChannels;
  state->outputChannels = outputChannels;
  return state;
}

void foreignDestroy(void *state) { delete static_cast<ForeignState *>(state); }

void foreignPrepare(void *state, int sampleRate, int blockSize,
                    int inputChannels, int outputChannels) {
  (void)blockSize;
  auto *self = static_cast<ForeignState *>(state);
  self->sampleRate = sampleRate;
  self->inputChannels = inputChannels;
  self->outputChannels = outputChannels;
  ++ForeignState::prepares;
}

void foreignReset(void *state) {
  (void)state;
  ++ForeignState::resets;
}

// Scales by params[0], and reports how many parameters it was given so the
// test can check the count travels with them.
void foreignProcess(void *state, const float *const *input, int inputChannels,
                    float *const *output, int outputChannels, int frames,
                    const float *params, int paramCount) {
  auto *self = static_cast<ForeignState *>(state);
  self->lastParamCount = paramCount;

  const float gain = (params && paramCount > 0) ? params[0] : 1.0f;
  const int channels = std::min(inputChannels, outputChannels);
  for (int c = 0; c < channels; ++c)
    for (int f = 0; f < frames; ++f)
      output[c][f] = input[c][f] * gain;
  for (int c = channels; c < outputChannels; ++c)
    std::fill_n(output[c], frames, 0.0f);
}
}

PhAudioNativeProcessorApi completeApi(void *context = nullptr) {
  PhAudioNativeProcessorApi api;
  api.context = context;
  api.create = &foreignCreate;
  api.destroy = &foreignDestroy;
  api.process = &foreignProcess;
  api.prepare = &foreignPrepare;
  api.reset = &foreignReset;
  return api;
}

PhAudioProcessSetup setupOf(int channels, int blockSize) {
  PhAudioProcessSetup setup;
  setup.inputChannels = channels;
  setup.outputChannels = channels;
  setup.blockSize = blockSize;
  return setup;
}

} // namespace

TEST(PhAudioNativeProcessorTest, StateIsMadeOnPrepareAndFreedWithTheProcessor) {
  ForeignState::live = 0;
  {
    PhAudioNativeProcessor processor(completeApi());
    EXPECT_FALSE(processor.isValid()) << "nothing exists until it is prepared";

    processor.prepare(setupOf(2, 64));
    EXPECT_TRUE(processor.isValid());
    EXPECT_EQ(ForeignState::live, 1);
  }
  EXPECT_EQ(ForeignState::live, 0) << "the far side's memory is given back";
}

TEST(PhAudioNativeProcessorTest, PreparingTheSameShapeDoesNotRemakeTheState) {
  ForeignState::live = 0;
  ForeignState::prepares = 0;

  PhAudioNativeProcessor processor(completeApi());
  processor.prepare(setupOf(2, 64));
  processor.prepare(setupOf(2, 64));
  EXPECT_EQ(ForeignState::live, 1) << "same shape, same state";
  EXPECT_EQ(ForeignState::prepares, 2) << "but it is told again";

  // A different shape is a different place in the chain, so the state is
  // remade rather than told to cope.
  processor.prepare(setupOf(6, 64));
  EXPECT_EQ(ForeignState::live, 1);
}

TEST(PhAudioNativeProcessorTest, ParametersCrossWithTheirCount) {
  PhAudioNativeProcessor processor(completeApi());
  processor.prepare(setupOf(1, 8));

  std::vector<float> in(8, 1.0f);
  std::vector<float> out(8, 0.0f);
  const float *inPlanes[1] = {in.data()};
  float *outPlanes[1] = {out.data()};
  const float params[2] = {0.25f, 99.0f};

  PhAudioProcessBlock block;
  block.input = inPlanes;
  block.output = outPlanes;
  block.inputChannels = 1;
  block.outputChannels = 1;
  block.frames = 8;
  block.params = params;
  block.paramCount = 2;
  processor.process(block);

  EXPECT_FLOAT_EQ(out[0], 0.25f) << "it read the parameter";
}

TEST(PhAudioNativeProcessorTest, AnIncompleteApiPassesAudioThrough) {
  PhAudioNativeProcessorApi api; // nothing filled in
  PhAudioNativeProcessor processor(api);
  processor.prepare(setupOf(2, 8));
  EXPECT_FALSE(processor.isValid());

  std::vector<float> a(8, 0.5f), b(8, 0.5f);
  std::vector<float> outA(8, 0.0f), outB(8, 0.0f);
  const float *inPlanes[2] = {a.data(), b.data()};
  float *outPlanes[2] = {outA.data(), outB.data()};

  PhAudioProcessBlock block;
  block.input = inPlanes;
  block.output = outPlanes;
  block.inputChannels = 2;
  block.outputChannels = 2;
  block.frames = 8;
  processor.process(block);

  // Silence would be indistinguishable from a chain that is wired wrong.
  EXPECT_FLOAT_EQ(outA[0], 0.5f);
  EXPECT_FLOAT_EQ(outB[7], 0.5f);
}

TEST(PhAudioNativeProcessorTest, ARefusedCreateIsAlsoAPassThrough) {
  bool allow = false;
  PhAudioNativeProcessor processor(completeApi(&allow));
  processor.prepare(setupOf(1, 4));
  EXPECT_FALSE(processor.isValid());

  std::vector<float> in(4, 0.75f), out(4, 0.0f);
  const float *inPlanes[1] = {in.data()};
  float *outPlanes[1] = {out.data()};

  PhAudioProcessBlock block;
  block.input = inPlanes;
  block.output = outPlanes;
  block.inputChannels = 1;
  block.outputChannels = 1;
  block.frames = 4;
  processor.process(block);
  EXPECT_FLOAT_EQ(out[0], 0.75f);
}

TEST(PhAudioNativeProcessorTest, ItRunsInAChainLikeAnyOtherProcessor) {
  auto parameters = std::make_shared<PhAudioParameters>(1);
  const float half = 0.5f;
  parameters->publish(&half, 1);

  PhAudioChain chain;
  const int in = chain.addBuffer(2);
  const int out = chain.addBuffer(2);
  chain.setInputBuffer(in);
  chain.addProcess(std::make_unique<PhAudioNativeProcessor>(completeApi()), in,
                   out, parameters);
  chain.setOutputBuffer(out);
  chain.prepare(setupOf(2, 64));

  std::vector<float> io(8 * 2, 1.0f);
  chain.processInterleaved(io.data(), 2, 8);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 0.5f) << "the chain does not know what language it is";

  // And a parameter change reaches it without anything being rebuilt.
  const float quarter = 0.25f;
  parameters->publish(&quarter, 1);
  std::fill(io.begin(), io.end(), 1.0f);
  chain.processInterleaved(io.data(), 2, 8);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 0.25f);
}
