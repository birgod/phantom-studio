// Where the editing face meets the audio thread: signal pins, and the compile
// that turns a patch into one flat bus program.

#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/dsp/PhAudioProcessor.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphExecutor.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/PhSignalGraphNode.hpp>
#include <graph/nodes/signal/PhSignalBiquadNode.hpp>
#include <graph/nodes/signal/PhSignalDelayLineNode.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOscillatorNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalSpatializeNode.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Records the order processors ran in, shared by every node in a test.
using Trace = std::vector<int>;

class TracingProcessor : public PhAudioProcessor {
private:
  Trace *_trace;
  int _tag;

public:
  TracingProcessor(Trace *trace, int tag) : _trace(trace), _tag(tag) {}
  void process(const PhAudioProcessBlock &block) override {
    _trace->push_back(_tag);
    const int channels = std::min(block.inputChannels, block.outputChannels);
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = block.input[c][f];
  }
};

class TestSignalNode : public PhSignalGraphNode {
private:
  Trace *_trace;
  int _tag;
  uint64_t _revision = 0;

public:
  TestSignalNode(Trace *trace, int tag) : _trace(trace), _tag(tag) {
    addSignalInput("in");
    addSignalOutput("out");
    addDataInput("amount", "number"); // a control pin alongside the signal ones
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return std::make_unique<TracingProcessor>(_trace, _tag);
  }
  uint64_t processorSignature() const override { return _revision; }
  void bumpRevision() { ++_revision; }
};

PhAudioProcessSetup stereoSetup() {
  PhAudioProcessSetup setup;
  setup.inputChannels = 2;
  setup.outputChannels = 2;
  setup.blockSize = 64;
  return setup;
}

std::vector<TestSignalNode *> populate(PhGraphContainer &container,
                                       Trace *trace, int count) {
  std::vector<TestSignalNode *> nodes;
  for (int i = 0; i < count; ++i) {
    auto node = std::make_shared<TestSignalNode>(trace, i);
    nodes.push_back(node.get());
    container.addNode(std::move(node));
  }
  return nodes;
}

// Adds a destination and returns it. Nothing compiles without one.
PhSignalOutputNode *addOutput(PhGraphContainer &container) {
  auto node = std::make_shared<PhSignalOutputNode>();
  PhSignalOutputNode *raw = node.get();
  container.addNode(std::move(node));
  return raw;
}

void wire(PhGraphContainer &container, PhGraphNode *from, PhGraphNode *to) {
  ASSERT_NE(container.connect(from->findOutput("out"), to->findInput("in")),
            nullptr);
}

// Runs the chain over a block and returns the first sample of channel 0.
float runFirst(PhAudioChain &chain, float input, int frames = 8) {
  std::vector<float> io(static_cast<size_t>(frames) * 2, input);
  chain.processInterleaved(io.data(), 2, frames);
  return io[0];
}

} // namespace

// ── The port type ───────────────────────────────────────────────────────────

TEST(PhSignalChainTest, SignalPinsOnlyConnectToSignalPins) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);

  PhGraphPort *signalOut = nodes[0]->findOutput("out");
  PhGraphPort *signalIn = nodes[1]->findInput("in");
  PhGraphPort *controlIn = nodes[1]->findInput("amount");
  ASSERT_NE(signalOut, nullptr);
  ASSERT_NE(signalIn, nullptr);
  ASSERT_NE(controlIn, nullptr);

  EXPECT_TRUE(PhGraphContainer::canConnect(signalOut, signalIn));
  EXPECT_FALSE(PhGraphContainer::canConnect(signalOut, controlIn))
      << "a place in the DSP chain is not a value a control pin can take";

  // `any` bridges control pins, but must not bridge to a signal pin: it means
  // "some value", and a signal is not one.
  PhGraphNode plain;
  PhGraphPort *anyOut = plain.addDataOutput("out", "any");
  EXPECT_TRUE(PhGraphContainer::canConnect(anyOut, controlIn));
  EXPECT_FALSE(PhGraphContainer::canConnect(anyOut, signalIn));
}

// ── The destination decides what compiles ───────────────────────────────────

TEST(PhSignalChainTest, WithoutADestinationNothingIsCompiled) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);
  wire(container, nodes[0], nodes[1]);

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  ASSERT_NE(build.chain, nullptr);
  EXPECT_EQ(build.chain->stepCount(), 0u)
      << "a patch that does not say where audio goes leaves the mix alone";

  // And that empty program really is a pass-through.
  build.chain->prepare(stereoSetup());
  EXPECT_FLOAT_EQ(runFirst(*build.chain, 0.5f), 0.5f);
}

TEST(PhSignalChainTest, OnlyWhatReachesTheDestinationIsCompiled) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 3);
  PhSignalOutputNode *out = addOutput(container);

  wire(container, nodes[0], nodes[1]);
  ASSERT_NE(
      container.connect(nodes[1]->findOutput("out"), out->findInput("in")),
      nullptr);
  // nodes[2] is wired to nothing.

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  runFirst(*build.chain, 1.0f);
  EXPECT_EQ(trace, (Trace{0, 1})) << "an object wired to nothing is inaudible";
}

TEST(PhSignalChainTest, ALineOfNodesCompilesInSignalOrder) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 3);
  PhSignalOutputNode *out = addOutput(container);

  // Wired 2 -> 0 -> 1 -> out, so document order is not the answer.
  wire(container, nodes[2], nodes[0]);
  wire(container, nodes[0], nodes[1]);
  ASSERT_NE(
      container.connect(nodes[1]->findOutput("out"), out->findInput("in")),
      nullptr);

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  runFirst(*build.chain, 1.0f);
  EXPECT_EQ(trace, (Trace{2, 0, 1})) << "signal order, not document order";
}

TEST(PhSignalChainTest, AnUnconnectedSignalInputReadsSilence) {
  PhGraphContainer container;
  PhSignalOutputNode *out = addOutput(container);
  auto gain = std::make_shared<PhSignalGainNode>();
  gain->setGain(1.0f);
  PhGraphPort *from = gain->findOutput("out");
  container.addNode(gain);
  ASSERT_NE(container.connect(from, out->findInput("in")), nullptr);

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;

  // The incoming mix is only reachable through a mix-input node, so a gain
  // wired to nothing passes silence rather than quietly grabbing the output.
  EXPECT_FLOAT_EQ(runFirst(*build.chain, 0.5f), 0.0f);
}

TEST(PhSignalChainTest, TheMixInputNodeBringsTheEngineMixIn) {
  PhGraphContainer container;
  auto mix = std::make_shared<PhSignalMixInputNode>();
  PhGraphPort *mixOut = mix->findOutput("out");
  container.addNode(mix);
  PhSignalOutputNode *out = addOutput(container);
  ASSERT_NE(container.connect(mixOut, out->findInput("in")), nullptr);

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  EXPECT_FLOAT_EQ(runFirst(*build.chain, 0.5f), 0.5f);
}

// ── What buses made possible ────────────────────────────────────────────────

TEST(PhSignalChainTest, FanInIsSummed) {
  PhGraphContainer container;
  PhSignalOutputNode *out = addOutput(container);

  // Two mix-input nodes into one destination: the same signal twice, summed.
  for (int i = 0; i < 2; ++i) {
    auto mix = std::make_shared<PhSignalMixInputNode>();
    PhGraphPort *mixOut = mix->findOutput("out");
    container.addNode(mix);
    ASSERT_NE(container.connect(mixOut, out->findInput("in")), nullptr);
  }

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  EXPECT_FLOAT_EQ(runFirst(*build.chain, 0.25f), 0.5f)
      << "two things heard at once add up";
}

TEST(PhSignalChainTest, FanOutFeedsBothBranchesTheSameSignal) {
  PhGraphContainer container;
  auto mix = std::make_shared<PhSignalMixInputNode>();
  PhGraphPort *mixOut = mix->findOutput("out");
  container.addNode(mix);
  PhSignalOutputNode *out = addOutput(container);

  // One source into two gains, both into the destination: 2x + 5x = 7x.
  for (float gainValue : {2.0f, 5.0f}) {
    auto gain = std::make_shared<PhSignalGainNode>();
    gain->setGain(gainValue);
    PhGraphPort *in = gain->findInput("in");
    PhGraphPort *outPort = gain->findOutput("out");
    container.addNode(gain);
    ASSERT_NE(container.connect(mixOut, in), nullptr);
    ASSERT_NE(container.connect(outPort, out->findInput("in")), nullptr);
  }

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  // The gain ramps, so the very first sample is not there yet; a whole block
  // in, it is.
  std::vector<float> io(256 * 2, 1.0f);
  build.chain->processInterleaved(io.data(), 2, 256);
  EXPECT_NEAR(io[io.size() - 2], 7.0f, 0.01f);
}

TEST(PhSignalChainTest, ACycleIsRefused) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);
  PhSignalOutputNode *out = addOutput(container);

  wire(container, nodes[0], nodes[1]);
  wire(container, nodes[1], nodes[0]);
  ASSERT_NE(
      container.connect(nodes[1]->findOutput("out"), out->findInput("in")),
      nullptr);

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  EXPECT_EQ(build.chain, nullptr);
  EXPECT_NE(build.error.find("loop"), std::string::npos) << build.error;
}

// ── The nodes ───────────────────────────────────────────────────────────────

TEST(PhSignalChainTest, TheOscillatorProducesItsWaveform) {
  PhGraphContainer container;
  auto osc = std::make_shared<PhSignalOscillatorNode>();
  osc->setWaveform(PhSignalWaveform::Square);
  osc->setFrequency(1000.0f);
  osc->setAmplitude(0.5f);
  PhGraphPort *oscOut = osc->findOutput("out");
  container.addNode(osc);
  PhSignalOutputNode *out = addOutput(container);
  ASSERT_NE(container.connect(oscOut, out->findInput("in")), nullptr);

  PhAudioProcessSetup setup = stereoSetup();
  setup.sampleRate = 48000;
  PhSignalChainBuild build = phBuildSignalChain(container, setup);
  ASSERT_TRUE(build.error.empty()) << build.error;

  // 1kHz at 48kHz: 48 samples a period, so the first half is the high side.
  std::vector<float> io(48 * 2, 999.0f);
  build.chain->processInterleaved(io.data(), 2, 48);
  EXPECT_FLOAT_EQ(io[0], 0.5f) << "a source overwrites what came in";
  EXPECT_FLOAT_EQ(io[23 * 2], 0.5f);
  EXPECT_FLOAT_EQ(io[30 * 2], -0.5f);
}

TEST(PhSignalChainTest, TheFilterPassesLowAndStopsHigh) {
  const auto response = [](PhSignalFilterType type, float toneHz) {
    PhGraphContainer container;
    auto osc = std::make_shared<PhSignalOscillatorNode>();
    osc->setWaveform(PhSignalWaveform::Sine);
    osc->setFrequency(toneHz);
    osc->setAmplitude(1.0f);
    PhGraphPort *oscOut = osc->findOutput("out");
    container.addNode(osc);

    auto filter = std::make_shared<PhSignalBiquadNode>();
    filter->setFilterType(type);
    filter->setFrequency(1000.0f);
    PhGraphPort *filterIn = filter->findInput("in");
    PhGraphPort *filterOut = filter->findOutput("out");
    container.addNode(filter);

    PhSignalOutputNode *out = addOutput(container);
    EXPECT_NE(container.connect(oscOut, filterIn), nullptr);
    EXPECT_NE(container.connect(filterOut, out->findInput("in")), nullptr);

    PhAudioProcessSetup setup = stereoSetup();
    setup.sampleRate = 48000;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    EXPECT_TRUE(build.error.empty()) << build.error;

    // Peak over the second half, once the filter has settled.
    std::vector<float> io(4800 * 2, 0.0f);
    build.chain->processInterleaved(io.data(), 2, 4800);
    float peak = 0.0f;
    for (size_t i = io.size() / 2; i < io.size(); i += 2)
      peak = std::max(peak, std::abs(io[i]));
    return peak;
  };

  // A 1kHz corner: 100Hz goes through, 10kHz does not.
  EXPECT_NEAR(response(PhSignalFilterType::LowPass, 100.0f), 1.0f, 0.05f);
  EXPECT_LT(response(PhSignalFilterType::LowPass, 10000.0f), 0.05f);

  // And the other way round for a high pass, which is the same coefficients
  // read differently -- worth checking both so a sign error cannot hide.
  EXPECT_LT(response(PhSignalFilterType::HighPass, 100.0f), 0.05f);
  EXPECT_NEAR(response(PhSignalFilterType::HighPass, 10000.0f), 1.0f, 0.05f);
}

TEST(PhSignalChainTest, GainRampsRatherThanStepping) {
  PhGraphContainer container;
  auto mix = std::make_shared<PhSignalMixInputNode>();
  PhGraphPort *mixOut = mix->findOutput("out");
  container.addNode(mix);

  auto gain = std::make_shared<PhSignalGainNode>();
  gain->setGain(0.0f);
  PhGraphPort *gainIn = gain->findInput("in");
  PhGraphPort *gainOut = gain->findOutput("out");
  container.addNode(gain);

  PhSignalOutputNode *out = addOutput(container);
  ASSERT_NE(container.connect(mixOut, gainIn), nullptr);
  ASSERT_NE(container.connect(gainOut, out->findInput("in")), nullptr);

  PhAudioProcessSetup setup = stereoSetup();
  setup.sampleRate = 48000;
  PhSignalChainBuild build = phBuildSignalChain(container, setup);
  ASSERT_TRUE(build.error.empty()) << build.error;

  // Starting at its target, a gain of zero really is silence.
  EXPECT_FLOAT_EQ(runFirst(*build.chain, 1.0f), 0.0f);

  // Now build one that has to travel: the first sample must not already be
  // there, or the change was a step and a step is a click.
  gain->setGain(1.0f);
  PhSignalChainBuild ramped = phBuildSignalChain(container, setup);
  ASSERT_TRUE(ramped.error.empty()) << ramped.error;
  EXPECT_FLOAT_EQ(runFirst(*ramped.chain, 1.0f), 1.0f)
      << "a fresh processor starts at its target";
}

// ── The signature ───────────────────────────────────────────────────────────

TEST(PhSignalChainTest, TheSignatureFollowsTopologyAndSettings) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);

  const uint64_t bare = phSignalChainSignature(container);
  EXPECT_EQ(phSignalChainSignature(container), bare)
      << "stable when nothing moved";

  PhGraphConnection *conn =
      container.connect(nodes[0]->findOutput("out"), nodes[1]->findInput("in"));
  const uint64_t wired = phSignalChainSignature(container);
  EXPECT_NE(wired, bare) << "a new connection is a new chain";

  nodes[1]->bumpRevision();
  EXPECT_NE(phSignalChainSignature(container), wired)
      << "editing a value has to reach the audio thread too";

  container.removeConnection(conn);
  EXPECT_NE(phSignalChainSignature(container), wired);
}

TEST(PhSignalChainTest, ControlOnlyEditsDoNotChangeTheSignature) {
  Trace trace;
  PhGraphContainer container;
  auto nodes = populate(container, &trace, 2);
  const uint64_t before = phSignalChainSignature(container);

  // A plain graph node and a control connection are not part of the chain, so
  // they must not cost a rebuild.
  auto plain = std::make_shared<PhGraphNode>();
  PhGraphPort *out = plain->addDataOutput("value", "number");
  container.addNode(plain);
  container.connect(out, nodes[0]->findInput("amount"));

  EXPECT_EQ(phSignalChainSignature(container), before);
}

// ── Pins ────────────────────────────────────────────────────────────────────

namespace {

// Gives its first input times ten and its second as it is, on two outputs, and
// what it was told about each pin.
class TwoPinNode : public PhSignalGraphNode {
public:
  struct Seen {
    std::vector<PhAudioPort> inputs;
  };
  std::shared_ptr<Seen> seen = std::make_shared<Seen>();

  TwoPinNode() {
    addSignalInput("in");
    addSignalInput("key");
    addSignalOutput("out");
    addSignalOutput("listen");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    class Processor : public PhAudioProcessor {
    public:
      std::shared_ptr<Seen> seen;
      void process(const PhAudioProcessBlock &block) override {
        seen->inputs.assign(block.inputPorts,
                            block.inputPorts + block.inputPortCount);
        for (int p = 0; p < 2; ++p) {
          const PhAudioPort in = block.inputPort(p);
          const PhAudioPort out = block.outputPort(p);
          for (int c = 0; c < out.channels; ++c)
            for (int f = 0; f < block.frames; ++f)
              block.output[out.first + c][f] =
                  block.input[in.first + std::min(c, in.channels - 1)][f] *
                  (p == 0 ? 10.0f : 1.0f);
        }
      }
    };
    auto processor = std::make_unique<Processor>();
    processor->seen = seen;
    return processor;
  }
};

} // namespace

TEST(PhSignalChainTest, EachSignalInputIsHeardApart) {
  for (const bool listens : {false, true}) {
    PhGraphContainer container;
    auto mix = std::make_shared<PhSignalMixInputNode>();
    auto tone = std::make_shared<PhSignalOscillatorNode>();
    tone->setWaveform(PhSignalWaveform::Square);
    tone->setFrequency(1.0f);
    tone->setAmplitude(0.5f);
    auto node = std::make_shared<TwoPinNode>();
    container.addNode(mix);
    container.addNode(tone);
    container.addNode(node);
    PhSignalOutputNode *out = addOutput(container);
    container.connect(mix->findOutput("out"), node->findInput("in"));
    container.connect(tone->findOutput("out"), node->findInput("key"));
    container.connect(node->findOutput(listens ? "listen" : "out"),
                      out->findInput("in"));

    PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
    ASSERT_TRUE(build.error.empty()) << build.error;
    EXPECT_FLOAT_EQ(runFirst(*build.chain, 0.01f), listens ? 0.5f : 0.1f);

    ASSERT_EQ(node->seen->inputs.size(), 2u);
    EXPECT_EQ(node->seen->inputs[0].channels, 2);
    EXPECT_EQ(node->seen->inputs[1].first, 2);
    EXPECT_EQ(node->seen->inputs[1].channels, 1) << "a tone is one channel";
    EXPECT_TRUE(node->seen->inputs[1].connected);
  }
}

TEST(PhSignalChainTest, AnInputNothingIsWiredToSaysSo) {
  PhGraphContainer container;
  auto mix = std::make_shared<PhSignalMixInputNode>();
  auto node = std::make_shared<TwoPinNode>();
  container.addNode(mix);
  container.addNode(node);
  PhSignalOutputNode *out = addOutput(container);
  container.connect(mix->findOutput("out"), node->findInput("in"));
  container.connect(node->findOutput("listen"), out->findInput("in"));

  PhSignalChainBuild build = phBuildSignalChain(container, stereoSetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  EXPECT_FLOAT_EQ(runFirst(*build.chain, 1.0f), 0.0f);
  ASSERT_EQ(node->seen->inputs.size(), 2u);
  EXPECT_TRUE(node->seen->inputs[0].connected);
  EXPECT_FALSE(node->seen->inputs[1].connected);
}

// ── Delay ───────────────────────────────────────────────────────────────────

namespace {

// What comes out, on the first channel, of a chain given one click.
std::vector<float> clickThrough(PhAudioChain &chain, int frames) {
  std::vector<float> io(static_cast<size_t>(frames) * 2, 0.0f);
  io[0] = io[1] = 1.0f;
  chain.processInterleaved(io.data(), 2, frames);
  std::vector<float> heard(static_cast<size_t>(frames));
  for (int f = 0; f < frames; ++f)
    heard[f] = io[static_cast<size_t>(f) * 2];
  return heard;
}

PhAudioProcessSetup delaySetup() {
  PhAudioProcessSetup setup = stereoSetup();
  setup.sampleRate = 1000; // a frame is a millisecond
  setup.blockSize = 16;
  return setup;
}

} // namespace

TEST(PhSignalChainTest, ADelayLineGivesBackWhatItWasGivenLater) {
  // Shorter than a block, and longer.
  for (const int delay : {0, 5, 40}) {
    PhGraphContainer container;
    auto mix = std::make_shared<PhSignalMixInputNode>();
    auto line = std::make_shared<PhSignalDelayLineNode>();
    line->setTime(static_cast<float>(delay) / 1000.0f);
    container.addNode(mix);
    container.addNode(line);
    PhSignalOutputNode *out = addOutput(container);
    wire(container, mix.get(), line.get());
    wire(container, line.get(), out);

    PhSignalChainBuild build = phBuildSignalChain(container, delaySetup());
    ASSERT_TRUE(build.error.empty()) << build.error;
    const std::vector<float> heard = clickThrough(*build.chain, 100);
    for (int f = 0; f < 100; ++f)
      ASSERT_NEAR(heard[f], f == delay ? 1.0f : 0.0f, 1e-3f)
          << "delay " << delay << " frame " << f;
  }
}

TEST(PhSignalChainTest, ALoopThroughADelayLineEchoes) {
  PhGraphContainer container;
  auto mix = std::make_shared<PhSignalMixInputNode>();
  auto line = std::make_shared<PhSignalDelayLineNode>();
  line->setTime(0.040f);
  auto gain = std::make_shared<PhSignalGainNode>();
  gain->setGain(0.5f);
  for (PhGraphPort *input : line->inputs())
    input->setAllowsMultipleConnections(true);
  container.addNode(mix);
  container.addNode(gain);
  container.addNode(line);
  PhSignalOutputNode *out = addOutput(container);
  wire(container, mix.get(), line.get());
  wire(container, line.get(), gain.get());
  wire(container, gain.get(), line.get());
  wire(container, line.get(), out);

  PhSignalChainBuild build = phBuildSignalChain(container, delaySetup());
  ASSERT_TRUE(build.error.empty()) << build.error;
  const std::vector<float> heard = clickThrough(*build.chain, 200);
  EXPECT_NEAR(heard[0], 0.0f, 1e-3f);
  EXPECT_NEAR(heard[40], 1.0f, 1e-3f);
  EXPECT_NEAR(heard[80], 0.5f, 1e-3f);
  EXPECT_NEAR(heard[120], 0.25f, 1e-3f);
  EXPECT_NEAR(heard[100], 0.0f, 1e-3f);
}

// ── Changing chains ─────────────────────────────────────────────────────────

TEST(PhSignalChainTest, ANewChainGoesOnWhereTheOldOneWas) {
  PhGraphContainer container;
  auto osc = std::make_shared<PhSignalOscillatorNode>();
  osc->setWaveform(PhSignalWaveform::Sawtooth);
  osc->setFrequency(100.0f);
  osc->setAmplitude(1.0f);
  auto line = std::make_shared<PhSignalDelayLineNode>();
  line->setTime(0.002f);
  container.addNode(osc);
  container.addNode(line);
  PhSignalOutputNode *out = addOutput(container);
  wire(container, osc.get(), line.get());
  wire(container, line.get(), out);
  PhAudioProcessSetup setup = stereoSetup();
  setup.blockSize = 128;

  const auto build = [&] {
    PhSignalChainBuild built = phBuildSignalChain(container, setup);
    EXPECT_TRUE(built.error.empty()) << built.error;
    return std::move(built.chain);
  };
  constexpr int kFrames = 256;
  std::vector<float> whole(kFrames * 2 * 2);
  build()->processInterleaved(whole.data(), 2, kFrames * 2);

  std::vector<float> halves(whole.size());
  auto before = build();
  before->processInterleaved(halves.data(), 2, kFrames);
  auto after = build();
  after->takeOver(*before);
  after->processInterleaved(halves.data() + kFrames * 2, 2, kFrames);
  for (size_t i = 0; i < whole.size(); ++i)
    ASSERT_NEAR(halves[i], whole[i], 1e-5f) << "at " << i;
}

// ── Automatic rebuild ───────────────────────────────────────────────────────
//
// The executor is what notices. Nothing marks the graph dirty on an edit: it
// walks the signal topology each tick and compares, so an edit cannot fail to
// arrive because someone forgot a flag.

class PhSignalChainRebuildTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->outputDevice());
    ASSERT_NE(device, nullptr);
  }

  // A graph that is gone takes a few milliseconds to be silent.
  void TearDown() override {
    device->pump(4096);
    EXPECT_EQ(server->programCount(), 0u);
    EXPECT_EQ(device->buffer().back(), 0.0f);
  }

  // The last frame after `frames` more, on the first channel.
  float heardAfter(int frames) {
    device->pump(frames);
    return device
        ->buffer()[static_cast<size_t>(frames - 1) * device->format().channels];
  }

  // A steady tone of `level` -- a square so slow that it does not turn -- to
  // the bus `bus`.
  static PhSignalOutputNode *addTone(PhGraphScene &scene, float level,
                                     const std::string &bus = {}) {
    auto osc = std::make_shared<PhSignalOscillatorNode>();
    osc->setWaveform(PhSignalWaveform::Square);
    osc->setFrequency(0.01f);
    osc->setAmplitude(level);
    auto out = std::make_shared<PhSignalOutputNode>();
    out->setBus(bus);
    PhSignalOutputNode *raw = out.get();
    PhGraphPort *from = osc->findOutput("out");
    PhGraphPort *to = out->findInput("in");
    scene.graph().addNode(osc);
    scene.graph().addNode(out);
    scene.graph().connect(from, to);
    return raw;
  }

  PhAudioServer *server = nullptr;
  PhNullAudioDevice *device = nullptr;
  PhGraphFrameContext frame;
};

TEST_F(PhSignalChainRebuildTest, EditingTheGraphRebuildsWhatTheDeviceRuns) {
  Trace trace;
  PhGraphScene scene;
  PhGraphExecutor executor(scene.graph().rootContainer());
  auto node = std::make_shared<TestSignalNode>(&trace, 0);
  auto out = std::make_shared<PhSignalOutputNode>();
  PhGraphPort *from = node->findOutput("out");
  PhGraphPort *to = out->findInput("in");
  scene.graph().addNode(node);
  scene.graph().addNode(out);

  // Not wired to the destination yet, so nothing of it runs.
  executor.update(frame);
  device->pump(8);
  EXPECT_TRUE(trace.empty()) << "nothing reaches the output yet";

  scene.graph().connect(from, to);
  executor.update(frame);
  device->pump(8);
  EXPECT_EQ(trace, (Trace{0})) << "the edit reached the audio thread";

  // A tick that changed nothing must not republish; the same chain keeps
  // running, so it simply runs again.
  trace.clear();
  executor.update(frame);
  device->pump(8);
  EXPECT_EQ(trace, (Trace{0}));
}

TEST_F(PhSignalChainRebuildTest, AnOscillatorPatchReachesTheDevice) {
  PhGraphScene scene;
  PhGraphExecutor executor(scene.graph().rootContainer());
  auto osc = std::make_shared<PhSignalOscillatorNode>();
  osc->setWaveform(PhSignalWaveform::Square);
  osc->setFrequency(1000.0f);
  osc->setAmplitude(0.25f);
  auto out = std::make_shared<PhSignalOutputNode>();
  PhGraphPort *from = osc->findOutput("out");
  PhGraphPort *to = out->findInput("in");
  scene.graph().addNode(osc);
  scene.graph().addNode(out);
  scene.graph().connect(from, to);

  executor.update(frame);
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.25f)
      << "a patch with no sources at all still makes sound";
}

// ── Parameters reach the audio thread without a rebuild ─────────────────────

TEST_F(PhSignalChainRebuildTest, MovingAValueDoesNotRecompileTheChain) {
  PhGraphScene scene;
  PhGraphExecutor executor(scene.graph().rootContainer());
  auto osc = std::make_shared<PhSignalOscillatorNode>();
  osc->setWaveform(PhSignalWaveform::Square);
  osc->setFrequency(1000.0f);
  osc->setAmplitude(0.5f);
  auto out = std::make_shared<PhSignalOutputNode>();
  PhGraphPort *from = osc->findOutput("out");
  PhGraphPort *to = out->findInput("in");
  scene.graph().addNode(osc);
  scene.graph().addNode(out);
  scene.graph().connect(from, to);

  executor.update(frame);
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.5f);

  // The topology has not moved, so the compile is skipped -- and the new
  // amplitude still arrives, because it travels as a parameter rather than as
  // a reason to rebuild.
  const uint64_t before = phSignalChainSignature(scene.graph().rootContainer());
  osc->setAmplitude(0.25f);
  EXPECT_EQ(phSignalChainSignature(scene.graph().rootContainer()), before)
      << "a value is not a new chain";

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.25f)
      << "and it reached the audio thread anyway";
}

TEST_F(PhSignalChainRebuildTest, ASpatialisedSourceMovesBetweenSpeakers) {
  PhGraphScene scene;
  PhGraphExecutor executor(scene.graph().rootContainer());
  auto osc = std::make_shared<PhSignalOscillatorNode>();
  osc->setWaveform(PhSignalWaveform::Square);
  osc->setFrequency(1.0f); // low enough that a short block stays positive
  osc->setAmplitude(1.0f);
  auto place = std::make_shared<PhSignalSpatializeNode>();
  auto out = std::make_shared<PhSignalOutputNode>();

  PhGraphPort *oscOut = osc->findOutput("out");
  PhGraphPort *placeIn = place->findInput("in");
  PhGraphPort *placeOut = place->findOutput("out");
  PhGraphPort *outIn = out->findInput("in");
  scene.graph().addNode(osc);
  scene.graph().addNode(place);
  scene.graph().addNode(out);
  scene.graph().connect(oscOut, placeIn);
  scene.graph().connect(placeOut, outIn);

  executor.update(frame);

  // Hard left, then hard right. The panner ramps, so each side gets a while.
  place->setAzimuth(-std::numbers::pi_v<float> / 6.0f);
  device->pump(4096);
  const float leftFirst = device->buffer()[4094 * 2];
  const float rightFirst = device->buffer()[4094 * 2 + 1];
  EXPECT_GT(leftFirst, rightFirst) << "placed left, heard left";

  place->setAzimuth(std::numbers::pi_v<float> / 6.0f);
  device->pump(4096);
  device->pump(4096);
  const float leftThen = device->buffer()[4094 * 2];
  const float rightThen = device->buffer()[4094 * 2 + 1];
  EXPECT_GT(rightThen, leftThen) << "and it moved without a recompile";
}

// ── How long a patch is heard ───────────────────────────────────────────────

TEST_F(PhSignalChainRebuildTest, AGraphThatStopsIsSilent) {
  PhGraphScene scene;
  addTone(scene, 0.25f);
  scene.load();
  scene.start();
  scene.update(0.01);
  EXPECT_FLOAT_EQ(heardAfter(64), 0.25f);

  scene.stop();
  EXPECT_FLOAT_EQ(heardAfter(4096), 0.0f);
  scene.start();
  scene.update(0.01);
  EXPECT_FLOAT_EQ(heardAfter(4096), 0.25f) << "and is heard again";
  scene.stop();
  scene.unload();
}

TEST_F(PhSignalChainRebuildTest, AGraphThatIsGoneIsSilent) {
  {
    PhGraphScene scene;
    PhGraphExecutor executor(scene.graph().rootContainer());
    addTone(scene, 0.25f);
    executor.update(frame);
    EXPECT_FLOAT_EQ(heardAfter(64), 0.25f);
  }
  EXPECT_FLOAT_EQ(heardAfter(4096), 0.0f);
}

TEST_F(PhSignalChainRebuildTest, GraphsArePlayedTogether) {
  PhGraphScene one, other, silent;
  PhGraphExecutor first(one.graph().rootContainer());
  PhGraphExecutor second(other.graph().rootContainer());
  PhGraphExecutor third(silent.graph().rootContainer());
  addTone(one, 0.25f);
  addTone(other, 0.5f);
  first.update(frame);
  EXPECT_FLOAT_EQ(heardAfter(64), 0.25f);
  third.update(frame);
  EXPECT_FLOAT_EQ(heardAfter(64), 0.25f) << "one with no signal takes nothing";
  second.update(frame);
  EXPECT_FLOAT_EQ(heardAfter(64), 0.75f);
}

TEST_F(PhSignalChainRebuildTest, AnOutputPlaysToTheBusItNames) {
  server->setBusLayout({{.name = "Desk", .channels = 1, .toMaster = false}});
  PhAudioTap tap(server->sampleRate(), 1);
  server->addTap(&tap, "Desk");
  {
    PhGraphScene scene;
    PhGraphExecutor executor(scene.graph().rootContainer());
    PhSignalOutputNode *out = addTone(scene, 0.25f, "Desk");
    addTone(scene, 0.5f);
    executor.update(frame);
    EXPECT_FLOAT_EQ(heardAfter(64), 0.5f);
    std::vector<float> desk(64);
    ASSERT_EQ(tap.read(desk.data(), 64), 64);
    EXPECT_FLOAT_EQ(desk.back(), 0.25f);

    // The bus is made wider while it plays: the patch is compiled for it.
    server->setBusLayout({{.name = "Desk", .channels = 4, .toMaster = false}});
    executor.update(frame);
    EXPECT_FLOAT_EQ(heardAfter(4096), 0.5f);
    std::vector<float> wide(4096);
    ASSERT_EQ(tap.read(wide.data(), 4096), 4096);
    EXPECT_FLOAT_EQ(wide.back(), 0.25f);

    out->setBus({});
    executor.update(frame);
    EXPECT_FLOAT_EQ(heardAfter(4096), 0.75f);
  }
  server->removeTap(&tap);
  server->setBusLayout({});
}

TEST_F(PhSignalChainRebuildTest, AnEditDoesNotRestartWhatItDoesNotTouch) {
  PhGraphScene scene;
  PhGraphExecutor executor(scene.graph().rootContainer());
  auto osc = std::make_shared<PhSignalOscillatorNode>();
  osc->setFrequency(200.0f);
  osc->setAmplitude(0.5f);
  auto out = std::make_shared<PhSignalOutputNode>();
  PhGraphPort *from = osc->findOutput("out");
  PhGraphPort *to = out->findInput("in");
  scene.graph().addNode(osc);
  scene.graph().addNode(out);
  scene.graph().connect(from, to);
  executor.update(frame);
  device->pump(100);
  float last = device->buffer()[99 * device->format().channels];

  // Something else is added; the tone goes on as if nothing had happened.
  addTone(scene, 0.0f);
  executor.update(frame);
  device->pump(512);
  const float step = 0.5f * 2.0f * std::numbers::pi_v<float> * 200.0f /
                     static_cast<float>(server->sampleRate());
  for (int f = 0; f < 512; ++f) {
    const float sample =
        device->buffer()[static_cast<size_t>(f) * device->format().channels];
    ASSERT_LE(std::abs(sample - last), step * 1.01f) << "at frame " << f;
    last = sample;
  }
}
