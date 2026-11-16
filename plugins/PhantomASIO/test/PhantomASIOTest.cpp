// The half of the plugin that does not touch Windows: sample layouts, and
// everything a stream does with a driver, against a driver that is not one.
//
// What this checks is procedure -- the order a driver is spoken to in, what is
// done with its buffers, what state it is left in. It cannot check that the
// real interface is declared the way real drivers implement it; that is the
// SDK's header, and it takes a Windows machine with a driver to find out.

#include <PhAsioSamples.hpp>
#include <PhAsioStream.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

struct FakeDriver : public PhAsioDriver {
  // Shared with the test, which outlives the stream that owns the driver.
  struct State {
    int inputs = 4;
    int outputs = 8;
    double rate = 44100.0;
    std::vector<double> rates = {44100.0, 48000.0, 96000.0};
    BufferSizes sizes{64, 2048, 512, -1};
    PhAsioSampleType inputType = PhAsioSampleType::Int32;
    PhAsioSampleType outputType = PhAsioSampleType::Int32;
    bool wantsOutputReady = true;
    bool refusesBuffers = false;

    std::vector<std::string> calls;
    std::vector<std::vector<uint8_t>> memory;
    std::vector<Channel> channels;
    int frames = 0;
    PhAsioDriverSink *sink = nullptr;
    int outputReadies = 0;
    bool alive = true;

    int32_t *samples(bool input, int index, int half) {
      for (const Channel &channel : channels)
        if (channel.input == input && channel.index == index)
          return static_cast<int32_t *>(channel.halves[half]);
      return nullptr;
    }
  };

  std::shared_ptr<State> state;
  explicit FakeDriver(std::shared_ptr<State> shared)
      : state(std::move(shared)) {}
  ~FakeDriver() override {
    state->calls.push_back("release");
    state->alive = false;
  }

  std::string name() const override { return "Fake 8x4"; }
  bool channelCounts(int *inputs, int *outputs) override {
    *inputs = state->inputs;
    *outputs = state->outputs;
    return true;
  }
  bool bufferSizes(BufferSizes *sizes) override {
    *sizes = state->sizes;
    return true;
  }
  bool canSampleRate(double rate) override {
    return std::find(state->rates.begin(), state->rates.end(), rate) !=
           state->rates.end();
  }
  double sampleRate() override { return state->rate; }
  bool setSampleRate(double rate) override {
    state->calls.push_back("setSampleRate");
    state->rate = rate;
    return true;
  }
  bool createBuffers(std::vector<Channel> &channels, int frames,
                     PhAsioDriverSink *sink) override {
    state->calls.push_back("createBuffers");
    if (state->refusesBuffers)
      return false;
    for (Channel &channel : channels)
      for (void *&half : channel.halves) {
        // Not silent: a half nobody writes must be noticed.
        state->memory.emplace_back(static_cast<size_t>(frames) * 4, 0x55);
        half = state->memory.back().data();
      }
    state->channels = channels;
    state->frames = frames;
    state->sink = sink;
    return true;
  }
  void disposeBuffers() override {
    state->calls.push_back("disposeBuffers");
    state->sink = nullptr;
  }
  PhAsioSampleType sampleType(bool input, int) override {
    return input ? state->inputType : state->outputType;
  }
  bool start() override {
    state->calls.push_back("start");
    return true;
  }
  void stop() override { state->calls.push_back("stop"); }
  bool outputReady() override {
    ++state->outputReadies;
    return state->wantsOutputReady;
  }
  std::string errorMessage() override { return "the driver's own words"; }
  void retire() override {
    if (state->calls.empty() || state->calls.back() != "retire")
      state->calls.push_back("retire");
  }
};

// Plays the left input back on output 3 at half level, and keeps what it saw.
struct Monitor : public PhAudioCallback {
  PhAudioBlock seen;
  int blocks = 0;
  void processAudio(const PhAudioBlock &block) override {
    seen = block;
    ++blocks;
    if (!block.output)
      return;
    for (int f = 0; f < block.frames; ++f) {
      EXPECT_FLOAT_EQ(block.output[f * block.outputChannels], 0.0f)
          << "the output arrives silent";
      block.output[f * block.outputChannels + 2] =
          block.input ? block.input[f * block.inputChannels] * 0.5f : 0.25f;
    }
  }
};

PhAudioDeviceDesc
describe(PhAudioCallback &callback,
         PhAudioDirection direction = PhAudioDirection::Duplex,
         int rate = 48000, int blockSize = 0) {
  PhAudioDeviceDesc desc;
  desc.direction = direction;
  desc.format.sampleRate = rate;
  desc.format.blockSize = blockSize;
  desc.callback = &callback;
  return desc;
}

constexpr int32_t kHalfScale = 1 << 30;

} // namespace

TEST(PhAsioSamplesTest, EveryLayoutSurvivesTheTripToFloatAndBack) {
  const float in[] = {0.0f, 0.5f, -0.5f, 0.25f, -1.0f};
  for (const PhAsioSampleType type :
       {PhAsioSampleType::Int16, PhAsioSampleType::Int24,
        PhAsioSampleType::Int32, PhAsioSampleType::Float32,
        PhAsioSampleType::Float64, PhAsioSampleType::Int32_16,
        PhAsioSampleType::Int32_18, PhAsioSampleType::Int32_20,
        PhAsioSampleType::Int32_24}) {
    uint8_t raw[5 * 8] = {};
    phAsioFromFloat(type, in, 1, raw, 5);
    float out[5] = {};
    phAsioToFloat(type, raw, out, 1, 5);
    for (int i = 0; i < 5; ++i)
      EXPECT_NEAR(out[i], in[i], 1e-4f) << "layout " << static_cast<int>(type);
  }
}

TEST(PhAsioSamplesTest, TheLayoutsAreTheOnesDriversUse) {
  const float half = 0.5f;
  int16_t s16 = 0;
  phAsioFromFloat(PhAsioSampleType::Int16, &half, 1, &s16, 1);
  EXPECT_EQ(s16, 16384);

  uint8_t s24[3] = {};
  const float minusHalf = -0.5f;
  phAsioFromFloat(PhAsioSampleType::Int24, &minusHalf, 1, s24, 1);
  EXPECT_EQ(s24[0], 0x00);
  EXPECT_EQ(s24[1], 0x00);
  EXPECT_EQ(s24[2], 0xC0) << "packed, least significant byte first";

  int32_t s32 = 0;
  phAsioFromFloat(PhAsioSampleType::Int32, &half, 1, &s32, 1);
  EXPECT_EQ(s32, kHalfScale);

  // 24 bits in a 32-bit container sit at the bottom of it.
  int32_t s24in32 = 0;
  phAsioFromFloat(PhAsioSampleType::Int32_24, &half, 1, &s24in32, 1);
  EXPECT_EQ(s24in32, 1 << 22);
}

TEST(PhAsioSamplesTest, AMixThatOvershootsClipsRatherThanWraps) {
  const float loud[] = {1.5f, -1.5f, 1.0f};
  int32_t s32[3] = {};
  phAsioFromFloat(PhAsioSampleType::Int32, loud, 1, s32, 3);
  EXPECT_EQ(s32[0], INT32_MAX);
  EXPECT_EQ(s32[1], INT32_MIN);
  EXPECT_EQ(s32[2], INT32_MAX) << "full scale is one below the wrap";

  int16_t s16[3] = {};
  phAsioFromFloat(PhAsioSampleType::Int16, loud, 1, s16, 3);
  EXPECT_EQ(s16[0], INT16_MAX);
  EXPECT_EQ(s16[1], INT16_MIN);
}

TEST(PhAsioSamplesTest, AChannelIsEveryNthSampleOfAnInterleavedBlock) {
  const int32_t channel[] = {kHalfScale, -kHalfScale};
  float block[6] = {9, 9, 9, 9, 9, 9};
  phAsioToFloat(PhAsioSampleType::Int32, channel, block + 1, 3, 2);
  EXPECT_FLOAT_EQ(block[1], 0.5f);
  EXPECT_FLOAT_EQ(block[4], -0.5f);
  EXPECT_FLOAT_EQ(block[0], 9.0f) << "its neighbours are left alone";
  EXPECT_FLOAT_EQ(block[2], 9.0f);
}

TEST(PhAsioSamplesTest, ABufferSizeIsOneTheDriverHas) {
  // No opinion: the driver's own.
  EXPECT_EQ(phAsioPickBufferSize(0, 64, 2048, 512, -1), 512);
  // Powers of two.
  EXPECT_EQ(phAsioPickBufferSize(256, 64, 2048, 512, -1), 256);
  EXPECT_EQ(phAsioPickBufferSize(300, 64, 2048, 512, -1), 256);
  EXPECT_EQ(phAsioPickBufferSize(16, 64, 2048, 512, -1), 64);
  EXPECT_EQ(phAsioPickBufferSize(1 << 20, 64, 2048, 512, -1), 2048);
  // A range and a step.
  EXPECT_EQ(phAsioPickBufferSize(100, 48, 480, 240, 48), 96);
  EXPECT_EQ(phAsioPickBufferSize(1000, 48, 480, 240, 48), 480);
  EXPECT_EQ(phAsioPickBufferSize(130, 48, 470, 240, 48), 144)
      << "never past the last step the range holds";
  // One size only.
  EXPECT_EQ(phAsioPickBufferSize(128, 441, 441, 441, 0), 441);
}

TEST(PhAsioStreamTest, ADriverIsOneDeviceWithEveryChannelBothWays) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  std::string error;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), &error);
  ASSERT_NE(stream, nullptr) << error;

  EXPECT_EQ(stream->name(), "Fake 8x4");
  EXPECT_EQ(stream->format().channels, 8);
  EXPECT_EQ(stream->inputChannels(), 4);
  EXPECT_EQ(stream->format().sampleRate, 48000)
      << "the driver could run at the rate asked for, so it was moved to it";
  EXPECT_EQ(stream->format().blockSize, 512);
  EXPECT_EQ(state->channels.size(), 12u);
  EXPECT_TRUE(state->channels.front().input) << "inputs first";
  EXPECT_EQ(state->calls, (std::vector<std::string>{"setSampleRate",
                                                    "createBuffers", "start"}));
}

TEST(PhAsioStreamTest, ABlockIsLaidOutInterleavedAndPutBackPerChannel) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);

  for (int half = 0; half < 2; ++half) {
    for (int c = 0; c < 4; ++c)
      for (int f = 0; f < state->frames; ++f)
        state->samples(true, c, half)[f] = c == 0 ? kHalfScale : 0;
    state->sink->bufferSwitch(half);

    EXPECT_EQ(monitor.seen.frames, 512);
    EXPECT_EQ(monitor.seen.inputChannels, 4);
    EXPECT_EQ(monitor.seen.outputChannels, 8);
    // Half of a half, on the third output and nowhere else.
    EXPECT_EQ(state->samples(false, 2, half)[0], kHalfScale / 2);
    EXPECT_EQ(state->samples(false, 2, half)[state->frames - 1],
              kHalfScale / 2);
    for (int c : {0, 1, 3, 7})
      EXPECT_EQ(state->samples(false, c, half)[0], 0)
          << "output " << c << " was written, with silence";
  }
  EXPECT_EQ(monitor.blocks, 2);
  EXPECT_EQ(state->outputReadies, 2);
}

TEST(PhAsioStreamTest, ADriverThatHasNoUseForOutputReadyIsToldOnce) {
  auto state = std::make_shared<FakeDriver::State>();
  state->wantsOutputReady = false;
  Monitor monitor;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);
  for (int i = 0; i < 4; ++i)
    state->sink->bufferSwitch(i & 1);
  EXPECT_EQ(state->outputReadies, 1);
}

TEST(PhAsioStreamTest, OneWayOpensOnlyThatWay) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  auto playing = PhAsioStream::open(
      std::make_unique<FakeDriver>(state),
      describe(monitor, PhAudioDirection::Playback), nullptr);
  ASSERT_NE(playing, nullptr);
  EXPECT_EQ(playing->format().channels, 8);
  EXPECT_EQ(playing->inputChannels(), 0);
  EXPECT_EQ(state->channels.size(), 8u);
  state->sink->bufferSwitch(0);
  EXPECT_EQ(monitor.seen.input, nullptr);
  EXPECT_EQ(state->samples(false, 2, 0)[0], kHalfScale / 2) << "0.25";
  playing.reset();

  state = std::make_shared<FakeDriver::State>();
  auto recording =
      PhAsioStream::open(std::make_unique<FakeDriver>(state),
                         describe(monitor, PhAudioDirection::Capture), nullptr);
  ASSERT_NE(recording, nullptr);
  EXPECT_EQ(recording->format().channels, 4)
      << "a device that records is as wide as what it records";
  EXPECT_EQ(recording->inputChannels(), 4);
  state->sink->bufferSwitch(0);
  EXPECT_EQ(monitor.seen.output, nullptr);
  EXPECT_EQ(monitor.seen.inputChannels, 4);
}

// The driver's rate is the hardware's. Nothing here converts, so a driver
// that cannot be moved says what it is at and the server decides.
TEST(PhAsioStreamTest, ADriverThatCannotChangeRateReportsItsOwn) {
  auto state = std::make_shared<FakeDriver::State>();
  state->rates = {44100.0};
  Monitor monitor;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);
  EXPECT_EQ(stream->format().sampleRate, 44100);
  EXPECT_EQ(state->calls.front(), "createBuffers") << "and was not asked to";
}

TEST(PhAsioStreamTest, TheBlockSizeAskedForIsFittedToTheDriver) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  auto stream = PhAsioStream::open(
      std::make_unique<FakeDriver>(state),
      describe(monitor, PhAudioDirection::Duplex, 48000, 100), nullptr);
  ASSERT_NE(stream, nullptr);
  EXPECT_EQ(stream->format().blockSize, 128);
  EXPECT_EQ(state->frames, 128);
}

TEST(PhAsioStreamTest, WhatCannotBeOpenedSaysWhyAndLetsTheDriverGo) {
  Monitor monitor;
  std::string error;

  auto state = std::make_shared<FakeDriver::State>();
  state->outputs = 0;
  EXPECT_EQ(PhAsioStream::open(std::make_unique<FakeDriver>(state),
                               describe(monitor), &error),
            nullptr);
  EXPECT_EQ(error, "it has no outputs");
  EXPECT_FALSE(state->alive);

  state = std::make_shared<FakeDriver::State>();
  state->rate = 0.0;
  state->rates.clear();
  EXPECT_EQ(PhAsioStream::open(std::make_unique<FakeDriver>(state),
                               describe(monitor), &error),
            nullptr);
  EXPECT_NE(error.find("no clock"), std::string::npos);

  state = std::make_shared<FakeDriver::State>();
  state->refusesBuffers = true;
  EXPECT_EQ(PhAsioStream::open(std::make_unique<FakeDriver>(state),
                               describe(monitor), &error),
            nullptr);
  EXPECT_EQ(error, "the driver's own words");

  // A layout the plugin does not carry: the buffers that were made are given
  // back before the driver is.
  state = std::make_shared<FakeDriver::State>();
  state->outputType = PhAsioSampleType::Unsupported;
  EXPECT_EQ(PhAsioStream::open(std::make_unique<FakeDriver>(state),
                               describe(monitor), &error),
            nullptr);
  EXPECT_NE(error.find("output 1"), std::string::npos);
  EXPECT_EQ(state->calls,
            (std::vector<std::string>{"setSampleRate", "createBuffers",
                                      "disposeBuffers", "retire", "release"}));
}

TEST(PhAsioStreamTest, ClosingStopsBeforeTheBuffersGo) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);
  state->calls.clear();
  stream.reset();
  EXPECT_EQ(state->calls, (std::vector<std::string>{
                              "retire", "stop", "disposeBuffers", "release"}));
}

// A driver whose settings were changed in its own window, or that was
// unplugged, asks to be reset. That is the device being lost: whoever holds it
// closes it and opens it again.
TEST(PhAsioStreamTest, AResetRequestIsTheDeviceBeingLost) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);
  EXPECT_FALSE(stream->isLost());

  state->sink->sampleRateChanged(48000.0);
  EXPECT_FALSE(stream->isLost()) << "told the rate it is already at";
  state->sink->sampleRateChanged(44100.0);
  EXPECT_TRUE(stream->isLost());

  state = std::make_shared<FakeDriver::State>();
  stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                              describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);
  state->sink->resetRequested();
  EXPECT_TRUE(stream->isLost());
}

// A lost device is silenced at once and closed out of the way. Until it is
// closed the driver keeps calling, and what it plays has to be silence -- not
// the last block, over and over.
TEST(PhAsioStreamTest, ASilencedStreamPlaysSilenceAndCallsNobody) {
  auto state = std::make_shared<FakeDriver::State>();
  Monitor monitor;
  auto stream = PhAsioStream::open(std::make_unique<FakeDriver>(state),
                                   describe(monitor), nullptr);
  ASSERT_NE(stream, nullptr);
  state->sink->bufferSwitch(0);
  ASSERT_NE(state->samples(false, 2, 0)[0], 0);

  stream->silence();
  EXPECT_EQ(state->calls.back(), "retire");
  state->sink->bufferSwitch(0);
  state->sink->bufferSwitch(1);
  EXPECT_EQ(monitor.blocks, 1);
  for (int half = 0; half < 2; ++half)
    for (int c = 0; c < 8; ++c)
      EXPECT_EQ(state->samples(false, c, half)[0], 0);
}
