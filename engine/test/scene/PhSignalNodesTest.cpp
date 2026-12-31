// What the signal nodes do to a sound: each compiled into a chain and run, and
// those that the graph talks to in a graph that plays.

#include <PhEngine.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/device/PhAudioOutputLink.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/dsp/PhAudioWavetable.hpp>
#include <codec/PhCodecs.hpp>
#include <codec/audio/PhWavFile.hpp>
#include <core/PhTransport.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphInterfaceNode.hpp>
#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/PhSignalGraphNode.hpp>
#include <graph/nodes/signal/PhSignalBandNodes.hpp>
#include <graph/nodes/signal/PhSignalBiquadNode.hpp>
#include <graph/nodes/signal/PhSignalChannelNodes.hpp>
#include <graph/nodes/signal/PhSignalClipPlayerNode.hpp>
#include <graph/nodes/signal/PhSignalCombNode.hpp>
#include <graph/nodes/signal/PhSignalCurveNode.hpp>
#include <graph/nodes/signal/PhSignalDelayLineNode.hpp>
#include <graph/nodes/signal/PhSignalDeviceInputNode.hpp>
#include <graph/nodes/signal/PhSignalDistortionNodes.hpp>
#include <graph/nodes/signal/PhSignalDynamicsNodes.hpp>
#include <graph/nodes/signal/PhSignalEnvelopeNode.hpp>
#include <graph/nodes/signal/PhSignalEqualizerNode.hpp>
#include <graph/nodes/signal/PhSignalFormulaNode.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalLooperNode.hpp>
#include <graph/nodes/signal/PhSignalMeterNodes.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOscillatorNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalPanNode.hpp>
#include <graph/nodes/signal/PhSignalPiecesNodes.hpp>
#include <graph/nodes/signal/PhSignalRampNodes.hpp>
#include <graph/nodes/signal/PhSignalRecorderNode.hpp>
#include <graph/nodes/signal/PhSignalReverbNode.hpp>
#include <graph/nodes/signal/PhSignalSpatializeNode.hpp>
#include <graph/nodes/signal/PhSignalSpreadNodes.hpp>
#include <graph/nodes/signal/PhSignalStateVariableNode.hpp>
#include <graph/nodes/signal/PhSignalTableNode.hpp>
#include <graph/nodes/signal/PhSignalTableWriteNode.hpp>
#include <graph/nodes/signal/PhSignalWavetableNode.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/audio/PhMicrophoneResource.hpp>
#include <resource/control/PhTableResource.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <numbers>
#include <thread>
#include <vector>

#include "../audio/PhFakeAudioBackend.hpp"
#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;

using Sound = std::vector<float>;

// A patch around the nodes under test. The Mix Input is what the test plays
// into it, and the Audio Output what is heard.
struct Patch {
  PhGraphContainer container;
  PhSignalMixInputNode *in = add<PhSignalMixInputNode>();
  PhSignalOutputNode *out = add<PhSignalOutputNode>();
  std::unique_ptr<PhAudioChain> chain;

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    container.addNode(std::move(node));
    return raw;
  }

  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_NE(container.connect(from->findOutput(output), to->findInput(input)),
              nullptr)
        << output << " to " << input;
  }

  void compile() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    ASSERT_TRUE(build.error.empty()) << build.error;
    // As an edit does.
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }

  // `stereo` through it, interleaved.
  Sound play(Sound stereo) {
    if (!chain)
      compile();
    if (chain)
      chain->processInterleaved(stereo.data(), 2,
                                static_cast<int>(stereo.size() / 2));
    return stereo;
  }
  Sound play(int frames, float level = 0.0f) {
    return play(Sound(static_cast<size_t>(frames) * 2, level));
  }
};

float left(const Sound &sound, int frame) {
  return sound[static_cast<size_t>(frame) * 2];
}
float right(const Sound &sound, int frame) {
  return sound[static_cast<size_t>(frame) * 2 + 1];
}

Sound tone(float hz, float level, int frames) {
  Sound sound;
  for (int f = 0; f < frames; ++f) {
    const auto x = static_cast<float>(
        level * std::sin(2.0 * std::numbers::pi * hz * f / kRate));
    sound.push_back(x);
    sound.push_back(x);
  }
  return sound;
}

// The loudest of the second half, once it has settled.
float peakOf(const Sound &sound) {
  float peak = 0.0f;
  for (size_t i = sound.size() / 2; i < sound.size(); ++i)
    peak = std::max(peak, std::abs(sound[i]));
  return peak;
}

// How strong `hz` is in the left channel, as the level of a sine.
double strength(const Sound &sound, double hz) {
  double re = 0.0;
  double im = 0.0;
  double weight = 0.0;
  const size_t frames = sound.size() / 2;
  for (size_t f = 0; f < frames; ++f) {
    const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * f / frames);
    const double angle = 2.0 * std::numbers::pi * hz * f / kRate;
    re += w * sound[f * 2] * std::cos(angle);
    im += w * sound[f * 2] * std::sin(angle);
    weight += w;
  }
  return 2.0 * std::sqrt(re * re + im * im) / weight;
}

// The response of one node with an `in` and an `output` to a tone.
template <typename T, typename Set>
float levelAt(float hz, const char *output, Set set) {
  Patch patch;
  T *node = patch.add<T>();
  set(*node);
  patch.wire(patch.in, "out", node, "in");
  patch.wire(node, output, patch.out, "in");
  return peakOf(patch.play(tone(hz, 0.1f, 9600))) / 0.1f;
}

} // namespace

// --- Operators outside a group ----------------------------------------------

TEST(PhSignalNodesTest, AnOperatorWorksByItself) {
  Patch patch;
  auto *times = patch.add<PhSignalMultiplyNode>();
  auto *half = patch.add<PhSignalConstantNode>();
  half->setValue(0.5f);
  patch.wire(patch.in, "out", times, "a");
  patch.wire(half, "out", times, "b");
  patch.wire(times, "out", patch.out, "in");
  const Sound sound = patch.play({0.2f, 0.4f, -0.6f, 0.8f});
  EXPECT_FLOAT_EQ(sound[0], 0.1f);
  EXPECT_FLOAT_EQ(sound[1], 0.2f) << "each channel by itself";
  EXPECT_FLOAT_EQ(sound[2], -0.3f);
  EXPECT_FLOAT_EQ(sound[3], 0.4f);
}

TEST(PhSignalNodesTest, TheOperatorsGiveWhatTheySay) {
  const auto of = [](auto make, float a, float b) {
    Patch patch;
    auto *node = patch.add<typename decltype(make)::type>();
    auto *first = patch.add<PhSignalConstantNode>();
    auto *second = patch.add<PhSignalConstantNode>();
    first->setValue(a);
    second->setValue(b);
    const auto inputs = node->inputs();
    patch.wire(first, "out", node, inputs[0]->name().c_str());
    if (inputs.size() > 1)
      patch.wire(second, "out", node, inputs[1]->name().c_str());
    patch.wire(node, "out", patch.out, "in");
    return left(patch.play(4), 3);
  };
#define PH_OF(Node, a, b) of(std::type_identity<Node>{}, a, b)
  EXPECT_NEAR(PH_OF(PhSignalModuloNode, -0.25f, 1.0f), 0.75f, 1e-6f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalModuloNode, 1.0f, 0.0f), 0.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalPowerNode, 3.0f, 2.0f), 9.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalPowerNode, -1.0f, 0.5f), 0.0f) << "no number";
  EXPECT_FLOAT_EQ(PH_OF(PhSignalLessNode, 1.0f, 2.0f), 1.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalGreaterNode, 1.0f, 2.0f), 0.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalEqualNode, 2.0f, 2.0f), 1.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalSelectNode, 1.0f, 0.3f), 0.3f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalSelectNode, 0.0f, 0.3f), 0.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalFloorNode, -0.5f, 0.0f), -1.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalSquareRootNode, 9.0f, 0.0f), 3.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalSquareRootNode, -9.0f, 0.0f), 0.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalExponentialNode, 0.0f, 0.0f), 1.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalBitAndNode, 12.7f, 10.0f), 8.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalBitOrNode, 12.0f, 10.0f), 14.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalBitXorNode, 12.0f, 10.0f), 6.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalBitNotNode, 5.0f, 0.0f), -6.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalBitShiftNode, 3.0f, 4.0f), 48.0f);
  EXPECT_FLOAT_EQ(PH_OF(PhSignalBitShiftNode, -5.0f, -1.0f), -3.0f);
#undef PH_OF
}

TEST(PhSignalNodesTest, APhasorRisesFromNoughtToOne) {
  Patch patch;
  auto *phasor = patch.add<PhSignalPhasorNode>();
  phasor->setFrequency(kRate / 8.0f);
  patch.wire(phasor, "out", patch.out, "in");
  Sound sound = patch.play(16);
  for (int f = 0; f < 16; ++f)
    EXPECT_NEAR(left(sound, f), (f % 8) / 8.0f, 1e-6f) << f;

  auto *more = patch.add<PhSignalConstantNode>();
  more->setValue(kRate / 8.0f);
  patch.wire(more, "out", phasor, "fm");
  patch.compile();
  sound = patch.play(8);
  EXPECT_NEAR(left(sound, 1) - left(sound, 0), 0.25f, 1e-6f)
      << "what comes in is added";
}

TEST(PhSignalNodesTest, APhasorTooSlowForAFloatStillMoves) {
  Patch patch;
  auto *phasor = patch.add<PhSignalPhasorNode>();
  phasor->setFrequency(0.001f);
  patch.wire(phasor, "out", patch.out, "in");
  patch.play(kRate * 4);
  EXPECT_NEAR(left(patch.play(1), 0), 0.004f, 1e-5f);
}

TEST(PhSignalNodesTest, NoiseHasItsColour) {
  const auto play = [](PhSignalNoiseColor color) {
    Patch patch;
    auto *noise = patch.add<PhSignalNoiseNode>();
    noise->setColor(color);
    patch.wire(noise, "out", patch.out, "in");
    return patch.play(kRate);
  };
  // The energy of an octave, against that of one five octaves up.
  const auto tilt = [](const Sound &sound) {
    const auto octave = [&](double from) {
      double sum = 0.0;
      for (int i = 0; i < 60; ++i) {
        const double s = strength(sound, from * (1.0 + i / 60.0));
        sum += s * s;
      }
      return sum / 60.0 * from;
    };
    return 10.0 * std::log10(octave(200.0) / octave(6400.0));
  };
  const Sound white = play(PhSignalNoiseColor::White);
  double sum = 0.0;
  for (int f = 0; f < kRate; ++f)
    sum += left(white, f);
  EXPECT_NEAR(sum / kRate, 0.0, 0.02);
  EXPECT_GT(peakOf(white), 0.95f);
  EXPECT_LE(peakOf(white), 1.0f);
  EXPECT_NEAR(tilt(white), -15.0, 5.0) << "each octave has twice as much";
  EXPECT_NEAR(tilt(play(PhSignalNoiseColor::Pink)), 0.0, 5.0);
  EXPECT_NEAR(tilt(play(PhSignalNoiseColor::Brown)), 15.0, 5.0);
}

TEST(PhSignalNodesTest, TwoNoisesAreNotOne) {
  Patch patch;
  auto *difference = patch.add<PhSignalSubtractNode>();
  patch.wire(patch.add<PhSignalNoiseNode>(), "out", difference, "a");
  patch.wire(patch.add<PhSignalNoiseNode>(), "out", difference, "b");
  patch.wire(difference, "out", patch.out, "in");
  EXPECT_GT(peakOf(patch.play(1024)), 0.5f);
}

TEST(PhSignalNodesTest, SampleAndHoldTakesWhatItIsWhenTheGateRises) {
  Patch patch;
  auto *hold = patch.add<PhSignalSampleHoldNode>();
  auto *split = patch.add<PhSignalSplitNode>();
  patch.wire(patch.in, "out", split, "in");
  patch.wire(split, "1", hold, "in");
  patch.wire(split, "2", hold, "gate");
  patch.wire(hold, "out", patch.out, "in");
  const Sound sound =
      patch.play({0.1f, 0.0f, 0.2f, 1.0f, 0.3f, 1.0f, 0.4f, 0.0f, 0.5f, 1.0f});
  EXPECT_FLOAT_EQ(left(sound, 0), 0.0f);
  EXPECT_FLOAT_EQ(left(sound, 1), 0.2f);
  EXPECT_FLOAT_EQ(left(sound, 2), 0.2f) << "not again while it is up";
  EXPECT_FLOAT_EQ(left(sound, 3), 0.2f);
  EXPECT_FLOAT_EQ(left(sound, 4), 0.5f);
}

TEST(PhSignalNodesTest, AValueGoesToTheNextInAStraightLine) {
  Patch patch;
  auto *value = patch.add<PhSignalValueNode>();
  value->setValue(0.25f);
  value->setTime(0.1f);
  patch.wire(value, "out", patch.out, "in");
  EXPECT_FLOAT_EQ(left(patch.play(1), 0), 0.25f) << "there from the start";

  value->setValue(1.25f);
  const Sound sound = patch.play(kRate / 5);
  EXPECT_NEAR(left(sound, kRate / 20), 0.75f, 0.03f);
  EXPECT_FLOAT_EQ(left(sound, kRate / 5 - 1), 1.25f);
  for (int f = 1; f < kRate / 5; ++f)
    ASSERT_GE(left(sound, f), left(sound, f - 1)) << f;
}

TEST(PhSignalNodesTest, ADelayIsAsManySamplesAsItSays) {
  Patch patch;
  auto *delay = patch.add<PhSignalDelayNode>();
  delay->setSamples(5);
  patch.wire(patch.in, "out", delay, "in");
  patch.wire(delay, "out", patch.out, "in");
  Sound click(512, 0.0f);
  click[0] = 1.0f;
  const Sound sound = patch.play(click);
  for (int f = 0; f < 256; ++f)
    ASSERT_FLOAT_EQ(left(sound, f), f == 5 ? 1.0f : 0.0f) << f;
}

// --- A group's own pins -----------------------------------------------------

TEST(PhSignalNodesTest, AGroupsPinsAreItsInputsAndOutputs) {
  Patch patch;
  auto *group = new PhContainerNode("Fold");
  patch.container.addNode(std::shared_ptr<PhGraphNode>(group));
  group->addSlot(PhGraphPortDirection::Input, "a", "signal");
  group->addSlot(PhGraphPortDirection::Input, "b", "signal");
  group->addSlot(PhGraphPortDirection::Output, "sum", "signal");
  group->addSlot(PhGraphPortDirection::Output, "difference", "signal");
  auto *add = group->addNode(std::make_shared<PhSignalAddNode>());
  auto *subtract = group->addNode(std::make_shared<PhSignalSubtractNode>());
  const auto inside = [&](PhGraphPort *from, PhGraphPort *to) {
    ASSERT_NE(group->container().connect(from, to), nullptr);
  };
  for (PhGraphNode *node : {add, subtract}) {
    inside(group->inputAnchor()->findOutput("a"), node->findInput("a"));
    inside(group->inputAnchor()->findOutput("b"), node->findInput("b"));
  }
  inside(add->findOutput("out"), group->outputAnchor()->findInput("sum"));
  inside(subtract->findOutput("out"),
         group->outputAnchor()->findInput("difference"));

  auto *tenth = patch.add<PhSignalConstantNode>();
  tenth->setValue(0.1f);
  patch.wire(patch.in, "out", group, "a");
  patch.wire(tenth, "out", group, "b");
  patch.wire(group, "difference", patch.out, "in");
  const Sound sound = patch.play({0.5f, 0.7f, 0.5f, 0.7f});
  EXPECT_FLOAT_EQ(sound[0], 0.4f) << "the pin that is wired, not their sum";
  EXPECT_FLOAT_EQ(sound[1], 0.6f) << "stereo stays stereo";
}

// --- Oscillator -------------------------------------------------------------

TEST(PhSignalNodesTest, FrequencyAndPhaseAreModulated) {
  Patch patch;
  auto *oscillator = patch.add<PhSignalOscillatorNode>();
  oscillator->setFrequency(1000.0f);
  auto *more = patch.add<PhSignalConstantNode>();
  more->setValue(500.0f);
  patch.wire(more, "out", oscillator, "fm");
  patch.wire(oscillator, "out", patch.out, "in");
  const Sound sound = patch.play(kRate / 2);
  EXPECT_NEAR(strength(sound, 1500.0), 0.5, 0.01);
  EXPECT_LT(strength(sound, 1000.0), 0.01);

  Patch turned;
  auto *still = turned.add<PhSignalOscillatorNode>();
  still->setFrequency(0.0f);
  auto *quarter = turned.add<PhSignalConstantNode>();
  quarter->setValue(0.25f);
  turned.wire(quarter, "out", still, "pm");
  turned.wire(still, "out", turned.out, "in");
  EXPECT_NEAR(left(turned.play(4), 3), 0.5f, 1e-6f);
}

// A sawtooth at a rate it does not go into: what folds back lands between its
// overtones, where there should be nothing.
TEST(PhSignalNodesTest, ASawtoothHasNoTonesThatAreNotItsOwn) {
  Patch patch;
  auto *oscillator = patch.add<PhSignalOscillatorNode>();
  oscillator->setWaveform(PhSignalWaveform::Sawtooth);
  oscillator->setAmplitude(1.0f);
  oscillator->setFrequency(5000.0f);
  patch.wire(oscillator, "out", patch.out, "in");
  const Sound sound = patch.play(kRate / 2);
  EXPECT_NEAR(strength(sound, 5000.0), 2.0 / std::numbers::pi, 0.05);
  // The seventh is at 35 kHz and comes back at 13: a plain ramp has 0.09 there.
  EXPECT_LT(strength(sound, 13000.0), 0.03);
}

// --- Filters ----------------------------------------------------------------

TEST(PhSignalNodesTest, TheFilterRaisesAndLowersParts) {
  const auto level = [](PhSignalFilterType type, float hz) {
    return levelAt<PhSignalBiquadNode>(hz, "out", [&](PhSignalBiquadNode &f) {
      f.setFilterType(type);
      f.setFrequency(1000.0f);
      f.setGain(6.0f);
    });
  };
  const float raised = std::pow(10.0f, 6.0f / 20.0f);
  EXPECT_NEAR(level(PhSignalFilterType::Peak, 1000.0f), raised, 0.05f);
  EXPECT_NEAR(level(PhSignalFilterType::Peak, 50.0f), 1.0f, 0.05f);
  EXPECT_NEAR(level(PhSignalFilterType::LowShelf, 50.0f), raised, 0.05f);
  EXPECT_NEAR(level(PhSignalFilterType::LowShelf, 15000.0f), 1.0f, 0.05f);
  EXPECT_NEAR(level(PhSignalFilterType::HighShelf, 15000.0f), raised, 0.05f);
  EXPECT_NEAR(level(PhSignalFilterType::HighShelf, 50.0f), 1.0f, 0.05f);
  for (const float hz : {50.0f, 1000.0f, 10000.0f})
    EXPECT_NEAR(level(PhSignalFilterType::AllPass, hz), 1.0f, 0.02f) << hz;
}

// What is drawn of a curve is what is heard of it.
TEST(PhSignalNodesTest, AnEqualizerDoesWhatItsCurveSays) {
  const PhAudioFilterCurve curve(
      {{PhAudioFilterType::HighPass, 100.0f, 0.0f, 0.707f, 24},
       {PhAudioFilterType::Peak, 1000.0f, 9.0f, 2.0f},
       {PhAudioFilterType::HighShelf, 5000.0f, -12.0f, 0.707f},
       {PhAudioFilterType::Peak, 300.0f, 24.0f, 1.0f, 12, false}});
  for (const float hz : {50.0f, 100.0f, 300.0f, 1000.0f, 5000.0f, 12000.0f}) {
    Patch patch;
    auto *equalizer = patch.add<PhSignalEqualizerNode>();
    equalizer->setCurve(curve);
    equalizer->setGain(-3.0f);
    patch.wire(patch.in, "out", equalizer, "in");
    patch.wire(equalizer, "out", patch.out, "in");
    // The last second: it has settled.
    const Sound sound = patch.play(tone(hz, 0.1f, 2 * kRate));
    const Sound settled(sound.end() - 2 * kRate, sound.end());
    EXPECT_NEAR(20.0 * std::log10(strength(settled, hz) / 0.1),
                curve.decibels(hz, kRate) - 3.0, 0.1)
        << hz;
  }
}

TEST(PhSignalNodesTest, ASteepPassIsFlatUpToItsCorner) {
  for (const int slope : {12, 24, 36, 48}) {
    const PhAudioFilterBand low{PhAudioFilterType::LowPass, 1000.0f, 0.0f,
                                0.70710678f, slope};
    EXPECT_NEAR(low.decibels(1000.0, kRate), -3.01, 0.01) << slope;
    EXPECT_NEAR(low.decibels(100.0, kRate), 0.0, 0.01) << slope;
    EXPECT_NEAR(low.decibels(2000.0, kRate) - low.decibels(4000.0, kRate),
                slope, slope * 0.08)
        << slope;
  }
}

// Moved, switched and added while a tone is heard: no step in it is larger
// than the tone's own.
TEST(PhSignalNodesTest, AnEqualizerIsChangedWithoutAClick) {
  Patch patch;
  auto *equalizer = patch.add<PhSignalEqualizerNode>();
  patch.wire(patch.in, "out", equalizer, "in");
  patch.wire(equalizer, "out", patch.out, "in");
  const Sound sound = tone(200.0f, 0.1f, kRate);
  const float before = peakOf(patch.play(sound));
  EXPECT_NEAR(before, 0.1f, 1e-3f) << "flat, to begin with";

  const PhAudioFilterBand bell{PhAudioFilterType::Peak, 200.0f, 12.0f, 1.0f};
  PhAudioFilterBand off = bell;
  off.enabled = false;
  PhAudioFilterBand far = bell;
  far.frequency = 4000.0f;
  far.gain = -12.0f;
  float last = 0.0f;
  float step = 0.0f;
  // A second is a whole number of its turns, so the tone goes on.
  for (const auto &bands : std::vector<std::vector<PhAudioFilterBand>>{
           {bell}, {far}, {bell, bell}, {off, bell}, {}}) {
    equalizer->setCurve(PhAudioFilterCurve(bands));
    const Sound heard = patch.play(sound);
    for (int f = 0; f < kRate; ++f) {
      step = std::max(step, std::abs(left(heard, f) - last));
      last = left(heard, f);
    }
  }
  // 24 dB up it is 1.6 high and 0.042 a frame at its steepest.
  EXPECT_LT(step, 0.05f);
  EXPECT_NEAR(peakOf(patch.play(sound)), 0.1f, 1e-3f) << "none is flat";
}

TEST(PhSignalNodesTest, FiltersAndBandsAreKeptInAFile) {
  PhSignalEqualizerNode equalizer;
  equalizer.setCurve(PhAudioFilterCurve(
      {{PhAudioFilterType::HighPass, 80.0f, 0.0f, 0.9f, 48},
       {PhAudioFilterType::Notch, 440.0f, 0.0f, 12.0f, 12, false}}));
  PhSignalEqualizerNode read;
  PhReflectionArchive::load(
      &read, read.typeInfo(),
      PhReflectionArchive::save(&equalizer, equalizer.typeInfo()));
  EXPECT_EQ(read.curve(), equalizer.curve());

  PhSignalMultibandCompressorNode compressor;
  compressor.setBands({{.upTo = 300.0f, .ratio = 8.0f}, {.makeup = 4.0f}});
  PhSignalMultibandCompressorNode other;
  PhReflectionArchive::load(
      &other, other.typeInfo(),
      PhReflectionArchive::save(&compressor, compressor.typeInfo()));
  EXPECT_EQ(other.bands(), compressor.bands());
}

TEST(PhSignalNodesTest, ACurveKeepsToWhatAFilterCanBe) {
  PhAudioFilterBand odd;
  odd.frequency = std::numeric_limits<float>::quiet_NaN();
  odd.gain = 1000.0f;
  odd.q = 0.0f;
  odd.slope = 30;
  const PhAudioFilterCurve curve(std::vector<PhAudioFilterBand>(20, odd));
  ASSERT_EQ(curve.bands().size(), PhAudioFilterCurve::kMostBands);
  EXPECT_EQ(curve.bands()[0].frequency, 1000.0f);
  EXPECT_EQ(curve.bands()[0].gain, 60.0f);
  EXPECT_GT(curve.bands()[0].q, 0.0f);
  EXPECT_EQ(curve.bands()[0].slope, 36);
}

// Taken apart and put together again it is as loud as it was, everywhere.
TEST(PhSignalNodesTest, ACrossoversPartsMakeTheWhole) {
  const auto level = [](float hz, bool low, bool high) {
    Patch patch;
    auto *crossover = patch.add<PhSignalCrossoverNode>();
    crossover->setFrequency(1000.0f);
    patch.wire(patch.in, "out", crossover, "in");
    if (low)
      patch.wire(crossover, "low", patch.out, "in");
    if (high)
      patch.wire(crossover, "high", patch.out, "in");
    const Sound sound = patch.play(tone(hz, 0.1f, kRate / 2));
    return peakOf(Sound(sound.begin() + kRate / 2, sound.end())) / 0.1f;
  };
  for (const float hz : {60.0f, 700.0f, 1000.0f, 1400.0f, 9000.0f})
    EXPECT_NEAR(level(hz, true, true), 1.0f, 0.01f) << hz;
  EXPECT_NEAR(level(1000.0f, true, false), 0.5f, 0.01f);
  EXPECT_NEAR(level(1000.0f, false, true), 0.5f, 0.01f);
  EXPECT_LT(level(4000.0f, true, false), 0.01f);
  EXPECT_LT(level(250.0f, false, true), 0.01f);
}

TEST(PhSignalNodesTest, TheStateVariableFilterSplitsTheSound) {
  const auto level = [](const char *output, float hz) {
    return levelAt<PhSignalStateVariableNode>(hz, output, [](auto &) {});
  };
  EXPECT_NEAR(level("lowPass", 100.0f), 1.0f, 0.02f);
  EXPECT_LT(level("lowPass", 10000.0f), 0.02f);
  EXPECT_LT(level("highPass", 100.0f), 0.02f);
  EXPECT_NEAR(level("highPass", 10000.0f), 1.0f, 0.02f);
  EXPECT_NEAR(level("bandPass", 1000.0f), 1.0f, 0.02f);
  EXPECT_LT(level("notch", 1000.0f), 0.02f);
  EXPECT_NEAR(level("notch", 50.0f), 1.0f, 0.02f);
}

TEST(PhSignalNodesTest, AFilterIsMovedInOctaves) {
  Patch patch;
  auto *filter = patch.add<PhSignalStateVariableNode>();
  filter->setFrequency(250.0f);
  auto *up = patch.add<PhSignalConstantNode>();
  up->setValue(2.0f);
  patch.wire(patch.in, "out", filter, "in");
  patch.wire(up, "out", filter, "modulation");
  patch.wire(filter, "bandPass", patch.out, "in");
  EXPECT_NEAR(peakOf(patch.play(tone(1000.0f, 0.1f, 9600))), 0.1f, 0.002f);
}

TEST(PhSignalNodesTest, ACombRingsOnOrDoesNot) {
  const auto play = [](PhSignalCombType type) {
    Patch patch;
    auto *comb = patch.add<PhSignalCombNode>();
    comb->setCombType(type);
    comb->setTime(10.0f / kRate);
    comb->setGain(0.5f);
    patch.wire(patch.in, "out", comb, "in");
    patch.wire(comb, "out", patch.out, "in");
    Sound click(80, 0.0f);
    click[0] = 1.0f;
    return patch.play(click);
  };
  const Sound back = play(PhSignalCombType::Feedback);
  EXPECT_NEAR(left(back, 0), 1.0f, 1e-4f);
  EXPECT_NEAR(left(back, 10), 0.5f, 1e-3f);
  EXPECT_NEAR(left(back, 20), 0.25f, 1e-3f);
  const Sound forward = play(PhSignalCombType::Feedforward);
  EXPECT_NEAR(left(forward, 10), 0.5f, 1e-3f);
  EXPECT_NEAR(left(forward, 20), 0.0f, 1e-3f);
  const Sound all = play(PhSignalCombType::AllPass);
  EXPECT_NEAR(left(all, 0), -0.5f, 1e-3f);
  EXPECT_NEAR(left(all, 10), 0.75f, 1e-3f);
}

TEST(PhSignalNodesTest, ADelayLinesTimeIsModulated) {
  Patch patch;
  auto *line = patch.add<PhSignalDelayLineNode>();
  line->setTime(0.001f);
  auto *more = patch.add<PhSignalConstantNode>();
  more->setValue(0.001f);
  patch.wire(patch.in, "out", line, "in");
  patch.wire(more, "out", line, "modulation");
  patch.wire(line, "out", patch.out, "in");
  Sound click(512, 0.0f);
  click[0] = 1.0f;
  const Sound sound = patch.play(click);
  EXPECT_NEAR(left(sound, 96), 1.0f, 0.01f);
  EXPECT_NEAR(left(sound, 48), 0.0f, 0.01f);
}

// The modulation of a line in a loop is not part of the loop.
TEST(PhSignalNodesTest, ADelayLineInALoopIsModulatedToo) {
  Patch patch;
  auto *line = patch.add<PhSignalDelayLineNode>();
  auto *gain = patch.add<PhSignalGainNode>();
  gain->setGain(0.5f);
  line->setTime(0.005f);
  auto *more = patch.add<PhSignalConstantNode>();
  more->setValue(0.005f);
  patch.wire(patch.in, "out", line, "in");
  patch.wire(more, "out", line, "modulation");
  patch.wire(line, "out", gain, "in");
  patch.wire(gain, "out", line, "in");
  patch.wire(line, "out", patch.out, "in");
  Sound click(2400, 0.0f);
  click[0] = 1.0f;
  const Sound sound = patch.play(click);
  EXPECT_NEAR(left(sound, 480), 1.0f, 0.01f);
  EXPECT_NEAR(left(sound, 960), 0.5f, 0.01f);
}

TEST(PhSignalNodesTest, AReverbDiesAwayInItsTime) {
  Patch patch;
  auto *reverb = patch.add<PhSignalReverbNode>();
  reverb->setDecay(1.0f);
  reverb->setDamping(0.0f);
  reverb->setMix(1.0f);
  patch.wire(patch.in, "out", reverb, "in");
  patch.wire(reverb, "out", patch.out, "in");
  // A burst of noise, and then nothing.
  Sound burst(static_cast<size_t>(kRate) * 2, 0.0f);
  uint32_t seed = 1;
  for (int f = 0; f < 2400; ++f) {
    seed = seed * 1664525 + 1013904223;
    burst[f * 2] = burst[f * 2 + 1] =
        static_cast<float>(seed >> 8) / (1 << 23) - 1.0f;
  }
  const Sound sound = patch.play(burst);
  const auto energy = [&](double from) {
    double sum = 0.0;
    const int first = static_cast<int>(from * kRate);
    for (int f = first; f < first + 4800; ++f)
      sum +=
          left(sound, f) * left(sound, f) + right(sound, f) * right(sound, f);
    return 10.0 * std::log10(sum);
  };
  EXPECT_NEAR(energy(0.2) - energy(0.7), 30.0, 5.0) << "half of 60 dB";
  EXPECT_GT(energy(0.2), -40.0) << "and it is heard";
  double both = 0.0;
  double apart = 0.0;
  for (int f = 9600; f < 14400; ++f) {
    both += left(sound, f) * right(sound, f);
    apart += left(sound, f) * left(sound, f);
  }
  EXPECT_LT(std::abs(both / apart), 0.5) << "the two sides differ";
}

// --- Shapers and dynamics ---------------------------------------------------

TEST(PhSignalNodesTest, DistortionBendsWhatIsLoud) {
  const auto bent = [](PhSignalDistortionShape shape, float level) {
    Patch patch;
    auto *node = patch.add<PhSignalDistortionNode>();
    node->setShape(shape);
    node->setDrive(0.0f);
    patch.wire(patch.in, "out", node, "in");
    patch.wire(node, "out", patch.out, "in");
    return left(patch.play(4, level), 3);
  };
  EXPECT_NEAR(bent(PhSignalDistortionShape::Soft, 0.5f), std::tanh(0.5f), 1e-5);
  EXPECT_NEAR(bent(PhSignalDistortionShape::Hard, 1.5f), 1.0f, 1e-5);
  EXPECT_NEAR(bent(PhSignalDistortionShape::Fold, 0.5f), 0.5f, 1e-5);
  EXPECT_NEAR(bent(PhSignalDistortionShape::Fold, 1.25f), 0.75f, 1e-5);
  EXPECT_NEAR(bent(PhSignalDistortionShape::Fold, -1.25f), -0.75f, 1e-5);
  EXPECT_NEAR(bent(PhSignalDistortionShape::Wrap, 0.5f), 0.5f, 1e-5);
  EXPECT_NEAR(bent(PhSignalDistortionShape::Wrap, 1.25f), -0.75f, 1e-5);
}

TEST(PhSignalNodesTest, ABitcrusherHasFewerStepsAndSamples) {
  Patch patch;
  auto *crusher = patch.add<PhSignalBitcrusherNode>();
  crusher->setBits(3.0f);
  crusher->setRate(kRate / 4.0f);
  patch.wire(patch.in, "out", crusher, "in");
  patch.wire(crusher, "out", patch.out, "in");
  const Sound sound = patch.play(tone(200.0f, 1.0f, 480));
  int changes = 0;
  for (int f = 0; f < 480; ++f) {
    const float steps = left(sound, f) * 4.0f;
    ASSERT_NEAR(steps, std::round(steps), 1e-5f) << f;
    if (f > 0 && left(sound, f) != left(sound, f - 1)) {
      ++changes;
      EXPECT_EQ(f % 4, 0);
    }
  }
  EXPECT_GT(changes, 8);
}

TEST(PhSignalNodesTest, ACompressorTurnsDownWhatIsPastTheThreshold) {
  const auto level = [](float in) {
    Patch patch;
    auto *compressor = patch.add<PhSignalCompressorNode>();
    compressor->setThreshold(-20.0f);
    compressor->setRatio(4.0f);
    compressor->setKnee(0.0f);
    patch.wire(patch.in, "out", compressor, "in");
    patch.wire(compressor, "out", patch.out, "in");
    return 20.0f * std::log10(left(patch.play(kRate / 2, in), kRate / 2 - 1));
  };
  EXPECT_NEAR(level(0.01f), -40.0f, 0.1f) << "below it nothing happens";
  EXPECT_NEAR(level(1.0f), -15.0f, 0.1f) << "20 past it are 5";
}

TEST(PhSignalNodesTest, AMultibandCompressorTurnsDownOnlyWhatIsLoud) {
  Patch patch;
  auto *compressor = patch.add<PhSignalMultibandCompressorNode>();
  auto bands = compressor->bands();
  ASSERT_EQ(bands.size(), 4u);
  for (auto &band : bands) {
    band.threshold = -20.0f;
    band.ratio = 4.0f;
    band.attack = 0.001f;
    band.release = 1.0f;
  }
  compressor->setBands(bands);
  compressor->setKnee(0.0f);
  patch.wire(patch.in, "out", compressor, "in");
  patch.wire(compressor, "out", patch.out, "in");
  // A loud low one and a quiet high one.
  Sound sound = tone(30.0f, 0.8f, kRate);
  const Sound quiet = tone(3000.0f, 0.05f, kRate);
  for (size_t i = 0; i < sound.size(); ++i)
    sound[i] += quiet[i];
  const Sound heard = patch.play(sound);
  const Sound settled(heard.begin() + kRate, heard.end());
  EXPECT_NEAR(strength(settled, 3000.0), 0.05, 0.002);
  // 18 dB past it are 4.5.
  EXPECT_NEAR(20.0 * std::log10(strength(settled, 30.0)), -15.5, 1.0);

  // One alone, and none of the others.
  compressor->setSolo(3);
  patch.play(sound);
  const Sound alone = patch.play(sound);
  // A little of it is in the parts beside it.
  EXPECT_NEAR(strength(alone, 3000.0), 0.05, 0.005);
  EXPECT_LT(strength(alone, 30.0), 1e-4);
}

// With nothing past its threshold it changes nothing, wherever it is taken
// apart: also where two of its corners are one, or in the wrong order.
TEST(PhSignalNodesTest, AMultibandCompressorsPartsMakeTheWhole) {
  const auto level = [](float hz, const std::vector<float> &corners) {
    return levelAt<PhSignalMultibandCompressorNode>(
        hz, "out", [&](PhSignalMultibandCompressorNode &node) {
          std::vector<PhSignalCompressorBand> bands;
          for (const float corner : corners)
            bands.push_back({.upTo = corner, .threshold = 0.0f});
          bands.push_back({.threshold = 0.0f});
          node.setBands(bands);
          node.setKnee(0.0f);
        });
  };
  for (const float hz : {60.0f, 120.0f, 500.0f, 1000.0f, 3000.0f, 9000.0f}) {
    EXPECT_NEAR(level(hz, {}), 1.0f, 0.03f) << hz;
    EXPECT_NEAR(level(hz, {120.0f, 1000.0f, 6000.0f}), 1.0f, 0.05f) << hz;
    EXPECT_NEAR(level(hz, {100.0f, 300.0f, 900.0f, 2700.0f, 8000.0f}), 1.0f,
                0.05f)
        << hz;
    EXPECT_NEAR(level(hz, {1000.0f, 1000.0f, 200.0f}), 1.0f, 0.05f) << hz;
  }
}

TEST(PhSignalNodesTest, AMultibandCompressorHasOneBandAtTheLeast) {
  PhSignalMultibandCompressorNode node;
  node.setBands({});
  EXPECT_EQ(node.bands().size(), 1u);
  node.setBands(std::vector<PhSignalCompressorBand>(9));
  EXPECT_EQ(node.bands().size(), 6u);
}

TEST(PhSignalNodesTest, ACompressorFollowsItsKey) {
  Patch patch;
  auto *compressor = patch.add<PhSignalCompressorNode>();
  compressor->setRatio(100.0f);
  auto *kick = patch.add<PhSignalConstantNode>();
  kick->setValue(1.0f);
  patch.wire(patch.in, "out", compressor, "in");
  patch.wire(compressor, "out", patch.out, "in");
  const float alone = left(patch.play(kRate / 2, 0.05f), kRate / 2 - 1);
  EXPECT_NEAR(alone, 0.05f, 1e-3f);
  patch.wire(kick, "out", compressor, "key");
  patch.compile();
  EXPECT_LT(left(patch.play(kRate / 2, 0.05f), kRate / 2 - 1), 0.01f);
}

TEST(PhSignalNodesTest, NothingGetsPastALimiter) {
  Patch patch;
  auto *limiter = patch.add<PhSignalLimiterNode>();
  limiter->setCeiling(-6.0f);
  patch.wire(patch.in, "out", limiter, "in");
  patch.wire(limiter, "out", patch.out, "in");
  const float ceiling = std::pow(10.0f, -6.0f / 20.0f);

  Sound sound = tone(440.0f, 0.1f, kRate);
  for (int f = 10000; f < 10400; ++f)
    sound[f * 2] = sound[f * 2 + 1] = f % 3 == 0 ? 4.0f : -2.5f;
  const Sound limited = patch.play(sound);
  for (float x : limited)
    ASSERT_LE(std::abs(x), ceiling * 1.0001f);
  // What was quiet anyway is only later: 5 ms.
  EXPECT_NEAR(left(limited, 5000), left(sound, 5000 - 239), 1e-4f);
  // It is down before the peak, not at it, so it does not jump.
  float jump = 0.0f;
  for (int f = 9800; f < 10230; ++f)
    jump = std::max(jump, std::abs(left(limited, f) - left(limited, f - 1)));
  EXPECT_LT(jump, 0.02f);
}

TEST(PhSignalNodesTest, ANoiseGateShutsOutTheQuiet) {
  Patch patch;
  auto *gate = patch.add<PhSignalNoiseGateNode>();
  patch.wire(patch.in, "out", gate, "in");
  patch.wire(gate, "out", patch.out, "in");
  EXPECT_LT(left(patch.play(4800, 0.005f), 4799), 1e-4f);
  EXPECT_NEAR(left(patch.play(4800, 0.5f), 4799), 0.5f, 1e-3f);
  EXPECT_NEAR(left(patch.play(1200, 0.007f), 1199), 0.007f, 1e-4f)
      << "still held";
  EXPECT_LT(left(patch.play(kRate * 2, 0.004f), kRate * 2 - 1), 1e-4f);
}

// --- Channels ---------------------------------------------------------------

TEST(PhSignalNodesTest, ChannelsAreTakenApartAndPutTogether) {
  Patch patch;
  auto *split = patch.add<PhSignalSplitNode>();
  auto *merge = patch.add<PhSignalMergeNode>();
  patch.wire(patch.in, "out", split, "in");
  patch.wire(split, "1", merge, "2");
  patch.wire(split, "2", merge, "1");
  patch.wire(merge, "out", patch.out, "in");
  const Sound sound = patch.play({0.1f, 0.2f, 0.3f, 0.4f});
  EXPECT_EQ(sound, (Sound{0.2f, 0.1f, 0.4f, 0.3f}));
}

TEST(PhSignalNodesTest, PinsTakenAwayComeBackWithTheirWires) {
  Patch patch;
  auto *merge = patch.add<PhSignalMergeNode>();
  auto *one = patch.add<PhSignalConstantNode>();
  one->setValue(1.0f);
  patch.wire(one, "out", merge, "2");
  patch.wire(merge, "out", patch.out, "in");
  EXPECT_FLOAT_EQ(right(patch.play(2), 1), 1.0f);
  merge->setSources(1);
  EXPECT_EQ(merge->findInput("2"), nullptr);
  patch.compile();
  EXPECT_FLOAT_EQ(right(patch.play(2), 1), 0.0f);
  merge->setSources(3);
  patch.compile();
  EXPECT_FLOAT_EQ(right(patch.play(2), 1), 1.0f);
}

TEST(PhSignalNodesTest, ACrossfadeChoosesAndMixes) {
  Patch patch;
  auto *fade = patch.add<PhSignalCrossfadeNode>();
  fade->setSources(3);
  for (int i = 1; i <= 3; ++i) {
    auto *level = patch.add<PhSignalConstantNode>();
    level->setValue(0.1f * static_cast<float>(i));
    patch.wire(level, "out", fade, std::to_string(i).c_str());
  }
  patch.wire(fade, "out", patch.out, "in");
  EXPECT_FLOAT_EQ(left(patch.play(4), 3), 0.1f);
  fade->setEqualPower(false);
  fade->setBlend(2.5f);
  patch.compile();
  EXPECT_NEAR(left(patch.play(4800), 4799), 0.25f, 1e-5f);

  fade->setBlend(1.0f);
  const Sound sound = patch.play(4800);
  float last = 0.25f;
  for (int f = 0; f < 4800; ++f) {
    ASSERT_LT(std::abs(left(sound, f) - last), 0.005f) << "a click at " << f;
    last = left(sound, f);
  }
  EXPECT_NEAR(last, 0.1f, 1e-5f);
}

TEST(PhSignalNodesTest, PanPutsASoundBetweenTheSpeakers) {
  const auto play = [](float at) {
    Patch patch;
    auto *pan = patch.add<PhSignalPanNode>();
    pan->setPan(at);
    auto *one = patch.add<PhSignalConstantNode>();
    one->setValue(1.0f);
    patch.wire(one, "out", pan, "in");
    patch.wire(pan, "out", patch.out, "in");
    return patch.play(1);
  };
  EXPECT_NEAR(play(-1.0f)[0], 1.0f, 1e-6f);
  EXPECT_NEAR(play(-1.0f)[1], 0.0f, 1e-6f);
  EXPECT_NEAR(play(0.0f)[0], std::sqrt(0.5f), 1e-6f);
  EXPECT_NEAR(play(0.0f)[1], std::sqrt(0.5f), 1e-6f);
  EXPECT_NEAR(play(1.0f)[1], 1.0f, 1e-6f);
}

// --- Envelope ---------------------------------------------------------------

TEST(PhSignalNodesTest, AnEnvelopeFollowsItsGateToTheSample) {
  Patch patch;
  auto *envelope = patch.add<PhSignalEnvelopeNode>();
  envelope->setAttack(0.01f);
  envelope->setDecay(0.01f);
  envelope->setSustain(0.5f);
  envelope->setRelease(0.01f);
  patch.wire(patch.in, "out", envelope, "gate");
  patch.wire(envelope, "out", patch.out, "in");
  Sound gate(static_cast<size_t>(kRate / 5) * 2, 0.0f);
  for (int f = 1000; f < 4000; ++f)
    gate[f * 2] = gate[f * 2 + 1] = 1.0f;
  const Sound sound = patch.play(gate);
  EXPECT_FLOAT_EQ(left(sound, 999), 0.0f);
  EXPECT_GT(left(sound, 1000), 0.0f);
  EXPECT_NEAR(left(sound, 1240), 0.5f, 0.01f);
  EXPECT_NEAR(left(sound, 1480), 1.0f, 0.02f);
  EXPECT_NEAR(left(sound, 3999), 0.5f, 0.001f);
  EXPECT_NEAR(left(sound, 4480), 0.0f, 0.01f);
}

TEST(PhSignalNodesTest, ATriggerIsANoteWithNoLength) {
  Patch patch;
  auto *envelope = patch.add<PhSignalEnvelopeNode>();
  envelope->setAttack(0.01f);
  envelope->setRelease(0.01f);
  patch.wire(envelope, "out", patch.out, "in");
  EXPECT_FLOAT_EQ(peakOf(patch.play(960)), 0.0f);
  envelope->process();
  const Sound sound = patch.play(2400);
  EXPECT_NEAR(left(sound, 479), 1.0f, 0.01f);
  EXPECT_NEAR(left(sound, 1500), 0.0f, 0.01f);
}

// --- Curve Signal -----------------------------------------------------------

namespace {

PhAnimationChannel curveOf(std::vector<PhKeyframe> keys) {
  for (PhKeyframe &key : keys)
    key.interp = PhKeyInterp::Linear;
  PhAnimationChannel curve;
  curve.setKeys(std::move(keys));
  return curve;
}

// Open from frame `from` until `to`, of `frames`.
Sound gateOf(int frames, int from, int to) {
  Sound gate(static_cast<size_t>(frames) * 2, 0.0f);
  for (int f = from; f < to; ++f)
    gate[static_cast<size_t>(f) * 2] = gate[static_cast<size_t>(f) * 2 + 1] =
        1.0f;
  return gate;
}

// The furthest it goes from one sample to the next.
float steepest(const Sound &sound) {
  float most = 0.0f;
  for (size_t i = 2; i < sound.size(); i += 2)
    most = std::max(most, std::abs(sound[i] - sound[i - 2]));
  return most;
}

} // namespace

// --- Wavetables --------------------------------------------------------------

namespace {

// A clip of rows that are each worked out by where they are: row, 0 to 1.
template <typename Of>
std::shared_ptr<PhAudioClipResource> rowsOf(int rows, int length, Of of) {
  std::vector<float> samples;
  for (int r = 0; r < rows; ++r)
    for (int i = 0; i < length; ++i)
      samples.push_back(
          static_cast<float>(of(r, static_cast<double>(i) / length)));
  auto resource = std::make_shared<PhAudioClipResource>();
  resource->setClip(std::make_shared<PhAudioClip>(
      std::make_shared<const std::vector<float>>(std::move(samples)), 1,
      kRate));
  return resource;
}

double sineOf(double turns) { return std::sin(2.0 * std::numbers::pi * turns); }

struct Tables {
  Patch patch;
  PhSignalWavetableNode *node = patch.add<PhSignalWavetableNode>();
  explicit Tables(const std::shared_ptr<PhAudioClipResource> &clip) {
    node->setClip(clip);
    node->setAmplitude(1.0f);
    patch.wire(node, "out", patch.out, "in");
  }
};

} // namespace

// Its first row is a sine and its second an octave above it.
TEST(PhSignalNodesTest, AWavetableGoesFromOneRowToAnother) {
  Tables tables(rowsOf(
      2, 2048, [](int row, double x) { return 0.5 * sineOf(x * (row + 1)); }));
  tables.node->setFrequency(750.0f);
  Sound sound = tables.patch.play(9600);
  for (int f = 0; f < 200; ++f)
    ASSERT_NEAR(left(sound, f), 0.5 * sineOf(750.0 * f / kRate), 1e-3) << f;
  tables.node->setRowPosition(1.0f);
  sound = tables.patch.play(24000);
  sound.erase(sound.begin(), sound.begin() + 4800);
  EXPECT_NEAR(strength(sound, 1500.0), 0.5, 1e-3);
  EXPECT_NEAR(strength(sound, 750.0), 0.0, 1e-3);
  tables.node->setRowPosition(0.25f);
  sound = tables.patch.play(24000);
  sound.erase(sound.begin(), sound.begin() + 4800);
  EXPECT_NEAR(strength(sound, 750.0), 0.375, 2e-3);
  EXPECT_NEAR(strength(sound, 1500.0), 0.125, 2e-3);
  tables.node->setBlend(false);
  sound = tables.patch.play(24000);
  sound.erase(sound.begin(), sound.begin() + 4800);
  EXPECT_NEAR(strength(sound, 750.0), 0.5, 1e-3) << "one or the other";
  EXPECT_NEAR(strength(sound, 1500.0), 0.0, 1e-3);
}

// Of a sawtooth only what the rate can carry is heard, however high it is, and
// all of that there is room for lower down.
TEST(PhSignalNodesTest, AHighWavetableHasNoOtherTones) {
  Tables tables(rowsOf(1, 2048, [](int, double x) { return 1.0 - 2.0 * x; }));
  const auto overtone = [](int n) { return 2.0 / (std::numbers::pi * n); };
  tables.node->setFrequency(5000.0f);
  const Sound high = tables.patch.play(48000);
  EXPECT_NEAR(strength(high, 5000.0), overtone(1), 0.005);
  EXPECT_NEAR(strength(high, 10000.0), overtone(2), 0.01);
  for (const double hz : {23000.0, 18000.0, 13000.0, 8000.0, 3000.0})
    EXPECT_LT(strength(high, hz), 3e-4) << hz;
  tables.node->setFrequency(100.0f);
  tables.patch.play(4800);
  const Sound low = tables.patch.play(48000);
  for (const int n : {1, 2, 10, 60, 100})
    EXPECT_NEAR(strength(low, 100.0 * n), overtone(n), 0.05 * overtone(n)) << n;
}

// Up over many octaves without a step: what is left out goes bit by bit.
TEST(PhSignalNodesTest, AWavetableGlidesWithoutAStep) {
  Tables tables(rowsOf(1, 2048, [](int, double x) {
    double value = 0.0;
    for (int n = 1; n <= 200; ++n)
      value += sineOf(n * x) / (n * 2.0);
    return value;
  }));
  tables.node->setFrequency(0.0f);
  tables.patch.wire(tables.patch.in, "out", tables.node, "fm");
  Sound sweep;
  for (int f = 0; f < 48000; ++f)
    for (int c = 0; c < 2; ++c)
      sweep.push_back(static_cast<float>(40.0 * std::exp2(7.0 * f / 48000.0)));
  const Sound sound = tables.patch.play(sweep);
  EXPECT_LT(*std::ranges::max_element(sound), 1.1f);
  EXPECT_GT(peakOf(sound), 0.4f);
  EXPECT_GT(*std::ranges::max_element(sound), 0.7f);
}

// By a phase of another's, also of rows that are no power of two long, or
// shared out evenly.
TEST(PhSignalNodesTest, AWavetableIsReadWhereAPhaseSays) {
  for (const bool shared : {false, true}) {
    Tables tables(rowsOf(
        3, 600, [](int row, double x) { return (row + 1) * 0.2 * sineOf(x); }));
    tables.node->setRowLength(shared ? 0 : 600);
    tables.node->setRows(3);
    EXPECT_NE(tables.node->status().message.find("3, of 600"),
              std::string::npos)
        << tables.node->status().message;
    tables.node->setRowPosition(0.5f);
    tables.patch.wire(tables.patch.in, "out", tables.node, "phase");
    Sound ramp;
    for (int f = 0; f < 9600; ++f)
      for (int c = 0; c < 2; ++c)
        ramp.push_back(static_cast<float>(f % 480) / 480.0f);
    const Sound sound = tables.patch.play(ramp);
    for (int f = 4800; f < 5280; ++f)
      ASSERT_NEAR(left(sound, f), 0.4 * sineOf(f / 480.0), 2e-3) << f;
  }
}

// Beats of a loop: rows too long to be waveforms are the clip as it is.
TEST(PhSignalNodesTest, AWavetablesRowsCanBeBeats) {
  constexpr int kBeat = 12000;
  Tables tables(rowsOf(4, kBeat, [](int row, double x) {
    return 0.2 * (row + 1) * sineOf(x * 50.0);
  }));
  tables.node->setRowLength(0);
  tables.node->setRows(4);
  tables.node->setBlend(false);
  tables.node->setRowPosition(0.6f); // the third
  tables.node->setFrequency(static_cast<float>(kRate) / kBeat);
  const Sound sound = tables.patch.play(kBeat);
  for (int f = 100; f < kBeat - 100; ++f)
    ASSERT_NEAR(left(sound, f), 0.6 * sineOf(50.0 * f / kBeat), 2e-3) << f;
}

TEST(PhSignalNodesTest, AnotherWavetableDoesNotClick) {
  const auto sine = rowsOf(1, 2048, [](int, double x) { return sineOf(x); });
  const auto quiet =
      rowsOf(1, 2048, [](int, double x) { return -0.5 * sineOf(x); });
  Tables tables(sine);
  tables.node->setFrequency(100.0f);
  Sound sound = tables.patch.play(4800 + 120); // to its top
  tables.node->setClip(quiet);
  tables.patch.compile();
  const Sound after = tables.patch.play(4800);
  sound.insert(sound.end(), after.begin(), after.end());
  float most = 0.0f;
  for (int f = 1; f < static_cast<int>(sound.size() / 2); ++f)
    most = std::max(most, std::abs(left(sound, f) - left(sound, f - 1)));
  EXPECT_LT(most, 0.05f);
  EXPECT_NEAR(peakOf(after), 0.5f, 0.01f);

  // Nothing to play is silence, and says so.
  Tables none(nullptr);
  EXPECT_FLOAT_EQ(peakOf(none.patch.play(960)), 0.0f);
  tables.node->setStart(100.0f);
  EXPECT_NE(tables.node->status().message.find("nothing"), std::string::npos);
  tables.patch.compile();
  EXPECT_NEAR(peakOf(tables.patch.play(9600)), 0.0f, 1e-4f);
  // More rows than it takes.
  tables.node->setStart(0.0f);
  tables.node->setRowLength(4);
  EXPECT_NE(tables.node->status().message.find("256"), std::string::npos);
}

// Going faster, no level is left or reached all at once, and none holds what is
// above half the rate.
TEST(PhSignalNodesTest, AWavetablesLevelsFadeIntoEachOther) {
  const auto clip = rowsOf(1, 2048, [](int, double x) { return sineOf(x); });
  const auto table = PhAudioWavetable::make(clip->clip(), {});
  ASSERT_TRUE(table && table->isBanded());
  double before = 0.0;
  for (double octave = -14.0; octave < -1.0; octave += 0.001) {
    const double step = std::exp2(octave);
    const auto detail = table->detail(step);
    const double place = detail.level + detail.next;
    ASSERT_GE(place, before - 1e-6) << step;
    ASSERT_LE(place - before, 0.02) << step;
    // Whole overtones: the last level has one.
    const double overtones = std::floor(1024.0 / std::exp2(detail.level / 2.0));
    ASSERT_LE(overtones * step, 0.5 + 1e-6) << step;
    before = place;
  }
  EXPECT_GT(before, 15.0);
}

TEST(PhSignalNodesTest, AWavetableIsAsWideAsItsClip) {
  std::vector<float> samples;
  for (int i = 0; i < 2048; ++i) {
    samples.push_back(static_cast<float>(0.5 * sineOf(i / 2048.0)));
    samples.push_back(static_cast<float>(0.25 * sineOf(i / 1024.0)));
  }
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setClip(std::make_shared<PhAudioClip>(
      std::make_shared<const std::vector<float>>(std::move(samples)), 2,
      kRate));
  Tables tables(clip);
  tables.node->setFrequency(375.0f);
  const Sound sound = tables.patch.play(4800);
  for (int f = 0; f < 4800; ++f) {
    ASSERT_NEAR(left(sound, f), 0.5 * sineOf(375.0 * f / kRate), 1e-3) << f;
    ASSERT_NEAR(right(sound, f), 0.25 * sineOf(750.0 * f / kRate), 1e-3) << f;
  }
}

// --- Ramps, and what is kept in pieces --------------------------------------

namespace {

// A ramp on the left and something else on the right, for two pins.
Sound besides(const std::vector<float> &a, const std::vector<float> &b) {
  Sound sound;
  for (size_t i = 0; i < a.size(); ++i) {
    sound.push_back(a[i]);
    sound.push_back(b[i]);
  }
  return sound;
}

// `node` with what is on the left at one input and on the right at another.
template <typename T>
T *addSplit(Patch &patch, const char *first, const char *second) {
  T *node = patch.add<T>();
  auto *split = patch.add<PhSignalSplitNode>();
  patch.wire(patch.in, "out", split, "in");
  patch.wire(split, split->outputs()[0]->name().c_str(), node, first);
  patch.wire(split, split->outputs()[1]->name().c_str(), node, second);
  return node;
}

std::vector<float> rampOf(int period, int frames) {
  std::vector<float> ramp;
  for (int f = 0; f < frames; ++f)
    ramp.push_back(static_cast<float>(f % period) / static_cast<float>(period));
  return ramp;
}

} // namespace

TEST(PhSignalNodesTest, ARampIsToldInSeconds) {
  const auto timed = [](const char *output, const Sound &ramp) {
    Patch patch;
    auto *time = patch.add<PhSignalRampTimeNode>();
    patch.wire(patch.in, "out", time, "ramp");
    patch.wire(time, output, patch.out, "in");
    return patch.play(ramp);
  };
  const std::vector<float> up = rampOf(4800, 14400); // a tenth of a second
  std::vector<float> down;
  for (const float x : up)
    down.push_back(1.0f - x);
  const Sound both = besides(up, down);
  const Sound elapsed = timed("elapsed", both);
  const Sound remaining = timed("remaining", both);
  const Sound start = timed("start", both);
  EXPECT_NEAR(left(elapsed, 4800 + 1200), 0.025f, 1e-4f);
  EXPECT_NEAR(left(remaining, 4800 + 1200), 0.075f, 1e-3f);
  EXPECT_NEAR(right(elapsed, 4800 + 1200), 0.025f, 1e-4f) << "down as well";
  EXPECT_NEAR(right(remaining, 4800 + 1200), 0.075f, 1e-3f);
  EXPECT_NEAR(left(remaining, 9599), 1.0f / kRate, 1e-5f);
  int starts = 0;
  for (int f = 0; f < 14400; ++f)
    starts += left(start, f) > 0.0f ? 1 : 0;
  EXPECT_EQ(starts, 3);
  EXPECT_FLOAT_EQ(left(start, 4800), 1.0f);
  EXPECT_FLOAT_EQ(left(start, 9600), 1.0f);

  // Slow, it is nearly the same number from one sample to the next.
  std::vector<float> slow;
  for (int f = 0; f < kRate; ++f)
    slow.push_back(0.9f + static_cast<float>(f) / (20.0f * kRate));
  EXPECT_NEAR(left(timed("remaining", besides(slow, slow)), kRate - 1), 1.0f,
              0.05f);

  // Once, and back to where it waits: that is not another beginning.
  std::vector<float> once(12000, 0.0f);
  for (int f = 0; f < 4800; ++f)
    once[static_cast<size_t>(2400 + f)] = static_cast<float>(f) / 4800.0f;
  std::fill(once.begin() + 7200, once.begin() + 9600, 1.0f);
  const Sound alone = besides(once, once);
  const Sound begins = timed("start", alone);
  float sum = 0.0f;
  for (int f = 0; f < 12000; ++f)
    sum += left(begins, f);
  EXPECT_FLOAT_EQ(sum, 1.0f);
  EXPECT_FLOAT_EQ(left(begins, 2401), 1.0f);
  EXPECT_NEAR(left(timed("elapsed", alone), 4800), 0.05f, 1e-4f);
  EXPECT_FLOAT_EQ(left(timed("elapsed", alone), 9000), 0.0f) << "it waits";
  EXPECT_FLOAT_EQ(left(timed("remaining", alone), 1000), 0.0f);
}

TEST(PhSignalNodesTest, ABentRampStillGoesFromOneEndToTheOther) {
  const auto bent = [](float bend) {
    Patch patch;
    auto *node = patch.add<PhSignalBendRampNode>();
    node->setBend(bend);
    patch.wire(patch.in, "out", node, "ramp");
    patch.wire(node, "out", patch.out, "in");
    return patch.play({0.0f, 0.0f, 0.25f, 0.25f, 0.5f, 0.5f, 1.0f, 1.0f});
  };
  for (const float bend : {-1.0f, -0.3f, 0.0f, 0.3f, 1.0f}) {
    const Sound sound = bent(bend);
    EXPECT_NEAR(left(sound, 0), 0.0f, 1e-6f) << bend;
    EXPECT_NEAR(left(sound, 3), 1.0f, 1e-6f) << bend;
  }
  EXPECT_NEAR(left(bent(0.0f), 2), 0.5f, 1e-6f);
  EXPECT_LT(left(bent(0.3f), 2), 0.25f) << "slow at first";
  EXPECT_GT(left(bent(-0.3f), 2), 0.75f);
  EXPECT_NEAR(left(bent(0.3f), 2) + left(bent(-0.3f), 2), 1.0f, 1e-5f);
}

TEST(PhSignalNodesTest, AParticleDriftsForAsLongAsItsRamp) {
  const auto drift = [](auto set, const char *output = "out",
                        Sound ramp =
                            besides(rampOf(4800, 48000), rampOf(4800, 48000))) {
    Patch patch;
    auto *node = patch.add<PhSignalParticleNode>();
    node->setMinimum(-1.0f);
    node->setMaximum(2.0f);
    set(*node);
    patch.wire(patch.in, "out", node, "ramp");
    patch.wire(node, output, patch.out, "in");
    return patch.play(std::move(ramp));
  };
  const auto fast = [](PhSignalParticleNode &node) {
    node.setSpeedSpread(100.0f);
    node.setInterval(0.01f);
  };
  const Sound sound = drift(fast);
  EXPECT_GE(*std::ranges::min_element(sound), -1.0f);
  EXPECT_LE(*std::ranges::max_element(sound), 2.0f);
  EXPECT_GT(*std::ranges::max_element(sound) - *std::ranges::min_element(sound),
            1.0f);
  EXPECT_EQ(sound, drift(fast)) << "the same chance";
  EXPECT_NE(left(sound, 3000), right(sound, 3000)) << "each its own";
  EXPECT_NE(sound, drift([&](PhSignalParticleNode &node) {
              fast(node);
              node.setSeed(1);
            }));

  // Without any chance in it: from the start on, as fast as it is told.
  const auto straight = [](PhSignalParticleNode &node) {
    node.setStart(0.0f);
    node.setStartSpread(0.0f);
    node.setSpeed(10.0f);
    node.setSpeedSpread(0.0f);
  };
  const Sound line = drift(straight);
  EXPECT_NEAR(left(line, 4800), 0.0f, 1e-6f) << "another begins";
  EXPECT_NEAR(left(line, 4800 + 2400), 0.5f, 1e-3f);
  EXPECT_NEAR(left(line, 4800 + 4799), 1.0f, 1e-3f);

  const auto at = [&](PhSignalParticleEdge edge, const char *output = "out") {
    // A third of its life at 30 a second is 1; the top is 2.
    return left(drift(
                    [&](PhSignalParticleNode &node) {
                      straight(node);
                      node.setSpeed(30.0f);
                      node.setEdge(edge);
                    },
                    output),
                4800 + 3840); // 2.4 on
  };
  EXPECT_NEAR(at(PhSignalParticleEdge::Bounce), 1.6f, 0.01f);
  EXPECT_NEAR(at(PhSignalParticleEdge::Wrap), -0.6f, 0.01f);
  EXPECT_NEAR(at(PhSignalParticleEdge::Stay), 2.0f, 1e-6f);
  EXPECT_FLOAT_EQ(at(PhSignalParticleEdge::Stay, "alive"), 1.0f);
  EXPECT_NEAR(at(PhSignalParticleEdge::End), 2.0f, 1e-6f);
  EXPECT_FLOAT_EQ(at(PhSignalParticleEdge::End, "alive"), 0.0f);

  EXPECT_FLOAT_EQ(peakOf(drift(straight, "alive", Sound(9600, 0.0f))), 0.0f)
      << "a ramp that waits has none";
}

TEST(PhSignalNodesTest, WhatIsNormalizedIsAsLoudAsIsWanted) {
  Patch patch;
  auto *node = patch.add<PhSignalNormalizeNode>();
  node->setLevel(-6.0206f); // half
  patch.wire(patch.in, "out", node, "in");
  patch.wire(node, "out", patch.out, "in");
  EXPECT_NEAR(peakOf(patch.play(tone(480.0f, 0.05f, kRate))), 0.5f, 0.005f);
  const Sound loud = patch.play(tone(480.0f, 0.8f, 9600));
  for (const float x : loud)
    ASSERT_LE(std::abs(x), 0.5001f) << "never louder, not at first either";
  // It remembers how loud it was, until it is told to forget.
  EXPECT_NEAR(peakOf(patch.play(tone(480.0f, 0.08f, kRate))), 0.05f, 0.002f);
  node->process();
  EXPECT_NEAR(peakOf(patch.play(tone(480.0f, 0.08f, kRate))), 0.5f, 0.005f);
  // No further up than it may.
  node->setMost(20.0f);
  node->process();
  EXPECT_NEAR(peakOf(patch.play(tone(480.0f, 0.001f, kRate))), 0.01f, 1e-4f);
  // Or it forgets by itself.
  node->setMost(40.0f);
  node->setRelease(0.05f);
  patch.play(tone(480.0f, 1.0f, 4800));
  EXPECT_GT(peakOf(patch.play(tone(480.0f, 0.1f, kRate))), 0.45f);
}

TEST(PhSignalNodesTest, BothSidesAreNormalizedAlike) {
  Patch patch;
  auto *node = patch.add<PhSignalNormalizeNode>();
  node->setLevel(0.0f);
  patch.wire(patch.in, "out", node, "in");
  patch.wire(node, "out", patch.out, "in");
  Sound sound = tone(480.0f, 0.4f, kRate);
  for (size_t i = 1; i < sound.size(); i += 2)
    sound[i] *= 0.25f;
  sound = patch.play(sound);
  EXPECT_NEAR(left(sound, kRate - 25), 4.0f * right(sound, kRate - 25), 1e-4f);
}

TEST(PhSignalNodesTest, StepsAreKeptAndGivenOneByOne) {
  // On the left what is kept, and on the right when: written while it is 1,
  // and asked for while it is -1, which another node turns over.
  const auto steps = [](auto set, const std::vector<float> &values, int asked) {
    Patch patch;
    auto *node = addSplit<PhSignalHoldStepsNode>(patch, "in", "write");
    set(*node);
    auto *turned = patch.add<PhSignalNegateNode>();
    auto *split = patch.add<PhSignalSplitNode>();
    patch.wire(patch.in, "out", split, "in");
    patch.wire(split, split->outputs()[1]->name().c_str(), turned, "in");
    patch.wire(turned, "out", node, "next");
    patch.wire(node, "out", patch.out, "in");
    std::vector<float> in, when;
    for (const float value : values)
      for (const float gate : {1.0f, 1.0f, 0.0f}) {
        in.push_back(value);
        when.push_back(gate);
      }
    for (int i = 0; i < asked; ++i)
      for (const float gate : {-1.0f, 0.0f}) {
        in.push_back(9.0f);
        when.push_back(gate);
      }
    const Sound sound = patch.play(besides(in, when));
    std::vector<float> given;
    for (int i = 0; i < asked; ++i)
      given.push_back(
          left(sound, static_cast<int>(values.size()) * 3 + i * 2 + 1));
    return given;
  };
  using Order = PhSignalStepOrder;
  using Values = std::vector<float>;
  const auto by = [](Order order, int size = 8) {
    return [=](PhSignalHoldStepsNode &node) {
      node.setOrder(order);
      node.setSize(size);
    };
  };
  EXPECT_EQ(steps(by(Order::Forward), {.1f, .2f, .3f}, 5),
            (Values{.1f, .2f, .3f, .1f, .2f}));
  EXPECT_EQ(steps(by(Order::Backward), {.1f, .2f, .3f}, 4),
            (Values{.3f, .2f, .1f, .3f}));
  EXPECT_EQ(steps(by(Order::Forward, 2), {.1f, .2f, .3f}, 3),
            (Values{.2f, .3f, .2f}))
      << "the oldest is gone";
  EXPECT_EQ(steps(by(Order::Forward), {}, 2), (Values{0.0f, 0.0f}));
  const Values shuffled = steps(by(Order::Shuffle), {.1f, .2f, .3f, .4f}, 40);
  for (size_t i = 0; i < shuffled.size(); i += 4) {
    Values round(shuffled.begin() + static_cast<std::ptrdiff_t>(i),
                 shuffled.begin() + static_cast<std::ptrdiff_t>(i) + 4);
    std::ranges::sort(round);
    EXPECT_EQ(round, (Values{.1f, .2f, .3f, .4f})) << "each once";
  }
  const Values random = steps(by(Order::Random), {.1f, .2f, .3f}, 60);
  for (const float value : {.1f, .2f, .3f})
    EXPECT_GT(std::ranges::count(random, value), 5);
}

TEST(PhSignalNodesTest, StepsAreReadWhereASignalSays) {
  Patch patch;
  auto *node = addSplit<PhSignalHoldStepsNode>(patch, "in", "write");
  auto *place = patch.add<PhSignalConstantNode>();
  patch.wire(place, "out", node, "at");
  patch.wire(node, "out", patch.out, "in");
  patch.play(besides({.1f, .1f, .2f, .2f, .4f, .4f}, {1, 0, 1, 0, 1, 0}));
  const auto at = [&](float across) {
    place->setValue(across);
    patch.compile(); // as an edit does: what it keeps goes over
    return left(patch.play(1), 0);
  };
  EXPECT_FLOAT_EQ(at(0.0f), 0.1f);
  EXPECT_FLOAT_EQ(at(0.5f), 0.2f);
  EXPECT_FLOAT_EQ(at(1.0f), 0.4f);
  EXPECT_FLOAT_EQ(at(7.0f), 0.4f);
  node->setSmooth(true);
  EXPECT_NEAR(at(0.75f), 0.3f, 1e-6f);
  node->process();
  EXPECT_FLOAT_EQ(at(0.5f), 0.0f) << "forgotten";
}

TEST(PhSignalNodesTest, ABeatIsPlayedInAnotherOrder) {
  constexpr int kPass = 4000;
  // Each sample tells when it was.
  const auto heard = [](auto set, int passes, int rampFrames) {
    Patch patch;
    auto *node = addSplit<PhSignalRearrangeNode>(patch, "in", "ramp");
    node->setPieces(4);
    node->setFade(0.0f);
    set(*node);
    patch.wire(node, "out", patch.out, "in");
    std::vector<float> in;
    for (int f = 0; f < passes * rampFrames; ++f)
      in.push_back(static_cast<float>(f) / 65536.0f);
    const Sound sound =
        patch.play(besides(in, rampOf(rampFrames, passes * rampFrames)));
    std::vector<float> frames;
    for (int f = 0; f < passes * rampFrames; ++f)
      frames.push_back(left(sound, f) * 65536.0f);
    return frames;
  };
  const auto as = [](std::vector<int> order) {
    return [=](PhSignalRearrangeNode &node) { node.setOrder(order); };
  };
  // From the second pass on, one as it was a pass before.
  const auto same = heard(as({}), 4, kPass);
  EXPECT_FLOAT_EQ(same[100], 0.0f) << "nothing was heard yet";
  for (int f = 2 * kPass; f < 4 * kPass; ++f)
    ASSERT_NEAR(same[static_cast<size_t>(f)], static_cast<float>(f - kPass),
                0.05f)
        << f;
  // And through the fades, which are between one sound and itself.
  const auto faded =
      heard([](PhSignalRearrangeNode &node) { node.setFade(0.01f); }, 4, kPass);
  for (int f = 2 * kPass; f < 4 * kPass; ++f)
    ASSERT_NEAR(faded[static_cast<size_t>(f)], static_cast<float>(f - kPass),
                0.05f)
        << f;

  const auto turned = heard(as({4, -1, 0, 2}), 3, kPass);
  const auto in = [&](int place, int frame) {
    return turned[static_cast<size_t>(2 * kPass + place * 1000 + frame)] -
           kPass;
  };
  EXPECT_NEAR(in(0, 10), 3010.0f, 0.1f);
  EXPECT_NEAR(in(1, 10), 989.0f, 0.1f) << "backwards";
  EXPECT_NEAR(in(1, 999), 0.0f, 0.1f);
  EXPECT_FLOAT_EQ(in(2, 500), -static_cast<float>(kPass)) << "silence";
  EXPECT_NEAR(in(3, 500), 1500.0f, 0.1f);

  // There is only so much room.
  const auto longer = heard(
      [](PhSignalRearrangeNode &node) { node.setLongest(0.1f); }, 3, 9600);
  EXPECT_NEAR(longer[2 * 9600 + 4000], 9600.0f + 4000.0f, 0.1f);
  EXPECT_FLOAT_EQ(longer[2 * 9600 + 6000], 0.0f);
}

TEST(PhSignalNodesTest, PiecesDoNotClickAndCanBeFrozen) {
  constexpr int kPass = 4800;
  Patch patch;
  auto *node = addSplit<PhSignalRearrangeNode>(patch, "in", "ramp");
  node->setPieces(4);
  node->setOrder({3, -2, 0, 1});
  patch.wire(node, "out", patch.out, "in");
  const auto pass = [&](float level, float hz) {
    std::vector<float> in;
    for (int f = 0; f < kPass * 4; ++f)
      in.push_back(static_cast<float>(
          level * std::sin(2.0 * std::numbers::pi * hz * f / kRate)));
    return patch.play(besides(in, rampOf(kPass, kPass * 4)));
  };
  // In a sine of 110 Hz one sample is at most 0.0072 from the next.
  const Sound sound = pass(0.5f, 110.0f);
  EXPECT_GT(peakOf(sound), 0.4f);
  float most = 0.0f;
  for (int f = 1; f < kPass * 4; ++f)
    most = std::max(most, std::abs(left(sound, f) - left(sound, f - 1)));
  EXPECT_LT(most, 0.03f);

  node->setFreeze(true);
  const Sound kept = pass(0.0f, 110.0f);
  EXPECT_GT(peakOf(kept), 0.4f) << "goes on with what it has";
  EXPECT_NEAR(left(kept, 3 * kPass + 700), left(kept, 2 * kPass + 700), 1e-4f);
  node->setFreeze(false);
  EXPECT_NEAR(peakOf(pass(0.0f, 110.0f)), 0.0f, 1e-6f);

  // A ramp that waits plays nothing, and what it waits for is not kept.
  EXPECT_NEAR(peakOf(patch.play(besides(std::vector<float>(9600, 0.5f),
                                        std::vector<float>(9600, 0.0f)))),
              0.0f, 1e-6f);
}

TEST(PhSignalNodesTest, ADrawnCurveIsGoneThroughWaitsAndEnds) {
  Patch patch;
  auto *curve = patch.add<PhSignalCurveNode>();
  // Up over the first half, and down.
  curve->setCurve(curveOf({{0.0, 0.0}, {0.5, 1.0}, {1.0, 0.0}}));
  curve->setDuration(0.02f); // 960 samples
  curve->setHold(0.5f);
  patch.wire(patch.in, "out", curve, "gate");
  patch.wire(curve, "out", patch.out, "in");
  const Sound sound = patch.play(gateOf(9600, 1000, 4000));
  EXPECT_FLOAT_EQ(left(sound, 999), 0.0f);
  EXPECT_NEAR(left(sound, 1240), 0.5f, 0.01f);
  EXPECT_NEAR(left(sound, 1480), 1.0f, 0.01f);
  EXPECT_NEAR(left(sound, 3999), 1.0f, 0.001f);
  EXPECT_NEAR(left(sound, 4240), 0.5f, 0.01f);
  EXPECT_NEAR(left(sound, 4500), 0.0f, 0.001f);
  EXPECT_NEAR(left(sound, 9599), 0.0f, 1e-6f);
}

// Closed on its way up it ends from where it is, not from the top; and opened
// again on its way down it goes up from there.
TEST(PhSignalNodesTest, ADrawnCurveNeverJumps) {
  Patch patch;
  auto *curve = patch.add<PhSignalCurveNode>();
  curve->setCurve(curveOf({{0.0, 0.0}, {0.5, 1.0}, {1.0, 0.0}}));
  curve->setDuration(0.2f); // 9600 samples
  curve->setHold(0.5f);
  patch.wire(patch.in, "out", curve, "gate");
  patch.wire(curve, "out", patch.out, "in");
  Sound gate = gateOf(24000, 100, 1300); // a quarter of the way up
  const Sound again = gateOf(24000, 3000, 24000);
  for (size_t i = 0; i < gate.size(); ++i)
    gate[i] = std::max(gate[i], again[i]);
  const Sound sound = patch.play(gate);
  EXPECT_NEAR(left(sound, 1299), 0.25f, 0.01f);
  EXPECT_LT(steepest(sound), 0.03f);
  EXPECT_NEAR(left(sound, 23999), 1.0f, 0.001f);
  // Where it waits is moved while it does.
  curve->setHold(0.25f);
  const Sound moved = patch.play(gateOf(4800, 0, 4800));
  EXPECT_LT(steepest(moved), 0.03f);
  EXPECT_NEAR(left(moved, 4799), 0.5f, 0.01f);
}

TEST(PhSignalNodesTest, ADrawnCurveGoesRoundOrOnceFromATrigger) {
  Patch patch;
  auto *curve = patch.add<PhSignalCurveNode>();
  curve->setCurve(curveOf({{0.0, 0.0}, {0.25, 1.0}, {0.5, 0.0}, {1.0, 0.0}}));
  curve->setDuration(0.02f);
  curve->setHold(0.5f);
  curve->setLoop(true);
  patch.wire(curve, "out", patch.out, "in");
  EXPECT_FLOAT_EQ(peakOf(patch.play(960)), 0.0f);
  curve->process();
  const Sound once = patch.play(4800);
  EXPECT_NEAR(left(once, 240), 1.0f, 0.01f);
  EXPECT_NEAR(left(once, 720), 0.0f, 0.001f);
  // Every 480 samples for as long as it is held.
  curve->setHeld(true);
  const Sound round = patch.play(4800);
  for (int top = 240; top < 4800; top += 480) {
    EXPECT_NEAR(left(round, top), 1.0f, 0.02f) << top;
    if (top > 240)
      EXPECT_NEAR(left(round, top - 240), 0.0f, 0.02f) << top;
  }
  curve->setHeld(false);
  patch.play(960);
  EXPECT_NEAR(peakOf(patch.play(960)), 0.0f, 1e-4f);
}

TEST(PhSignalNodesTest, ADrawnCurveIsAShapeForAnotherSignal) {
  Patch patch;
  auto *curve = patch.add<PhSignalCurveNode>();
  curve->setCurve(curveOf({{0.0, -1.0}, {0.5, 3.0}, {1.0, 0.0}}));
  patch.wire(patch.in, "out", curve, "at");
  patch.wire(curve, "out", patch.out, "in");
  const Sound sound = patch.play({0.0f, 0.25f, 0.5f, 0.75f, 7.0f, -1.0f});
  EXPECT_NEAR(sound[0], -1.0f, 1e-3f);
  EXPECT_NEAR(sound[1], 1.0f, 1e-3f);
  EXPECT_NEAR(sound[2], 3.0f, 1e-3f);
  EXPECT_NEAR(sound[3], 1.5f, 1e-3f);
  EXPECT_NEAR(sound[4], 0.0f, 1e-3f);
  EXPECT_NEAR(sound[5], -1.0f, 1e-3f);
  // Drawn anew it is heard at once, and with no keys it is nothing.
  curve->setCurve({});
  EXPECT_FLOAT_EQ(peakOf(patch.play({0.0f, 0.5f})), 0.0f);
}

// --- Signal Expression ------------------------------------------------------

TEST(PhSignalNodesTest, AFormulaIsWorkedOutForEverySample) {
  Patch patch;
  auto *formula = patch.add<PhSignalFormulaNode>();
  formula->setExpression("clamp(a * 2, -b, b) + (a > 0 ? 0.1 : 0)");
  auto *most = patch.add<PhSignalConstantNode>();
  most->setValue(0.5f);
  patch.wire(patch.in, "out", formula, "a");
  patch.wire(most, "out", formula, "b");
  patch.wire(formula, "out", patch.out, "in");
  const Sound sound = patch.play({0.1f, 0.4f, -0.1f, -0.4f});
  EXPECT_NEAR(sound[0], 0.3f, 1e-6f);
  EXPECT_NEAR(sound[1], 0.6f, 1e-6f);
  EXPECT_NEAR(sound[2], -0.2f, 1e-6f);
  EXPECT_NEAR(sound[3], -0.5f, 1e-6f);
}

TEST(PhSignalNodesTest, AFormulaLeavesOutTheLowBits) {
  Patch patch;
  auto *formula = patch.add<PhSignalFormulaNode>();
  formula->setExpression("bitand(in * 32768, bitnot(255)) / 32768");
  patch.wire(patch.in, "out", formula, "in");
  patch.wire(formula, "out", patch.out, "in");
  const Sound sound = patch.play({0.5f, 0.501f, -0.5f, -0.501f});
  EXPECT_FLOAT_EQ(sound[0], 0.5f);
  EXPECT_FLOAT_EQ(sound[1], 0.5f);
  EXPECT_FLOAT_EQ(sound[2], -0.5f);
  EXPECT_FLOAT_EQ(sound[3], -0.5078125f) << "down, below zero too";
}

TEST(PhSignalNodesTest, AFormulaKnowsWhatItGaveLast) {
  Patch patch;
  auto *formula = patch.add<PhSignalFormulaNode>();
  formula->setExpression("last + (in - last) * 0.5");
  EXPECT_EQ(formula->inputs().size(), 1u);
  patch.wire(patch.in, "out", formula, "in");
  patch.wire(formula, "out", patch.out, "in");
  const Sound sound = patch.play(3, 1.0f);
  EXPECT_FLOAT_EQ(left(sound, 0), 0.5f);
  EXPECT_FLOAT_EQ(left(sound, 1), 0.75f);
  EXPECT_FLOAT_EQ(left(sound, 2), 0.875f);
}

// The rows it has with no table: one memory for each channel.
TEST(PhSignalNodesTest, AFormulaIsADelayLine) {
  Patch patch;
  auto *formula = patch.add<PhSignalFormulaNode>();
  formula->setExpression("write(time * sampleRate, in + "
                         "read(time * sampleRate - 1000) * 0.5); "
                         "read(time * sampleRate - 1000)");
  EXPECT_EQ(formula->inputs().size(), 1u);
  EXPECT_EQ(formula->status().severity, PhSeverity::Error) << "no rows";
  formula->setRows(1500);
  EXPECT_EQ(formula->status().severity, PhSeverity::Ok);
  EXPECT_FALSE(formula->isListener());
  patch.wire(patch.in, "out", formula, "in");
  patch.wire(formula, "out", patch.out, "in");
  Sound click(8000, 0.0f);
  click[0] = 1.0f;
  click[21] = -0.5f; // the right one, ten later
  const Sound sound = patch.play(click);
  for (int f = 0; f < 4000; ++f) {
    const float l = f == 1000 ? 1.0f : f == 2000 ? 0.5f : f == 3000 ? 0.25f : 0;
    const float r = f == 1010   ? -0.5f
                    : f == 2010 ? -0.25f
                    : f == 3010 ? -0.125f
                                : 0;
    ASSERT_NEAR(left(sound, f), l, 1e-5f) << f;
    ASSERT_NEAR(right(sound, f), r, 1e-5f) << f;
  }
  // Another formula goes on with what is in it.
  formula->setExpression("write(time * sampleRate, in); "
                         "read(time * sampleRate - 1000)");
  patch.compile();
  const Sound after = patch.play(100);
  EXPECT_NEAR(left(after, 0), 0.125f, 1e-4f);
  EXPECT_NEAR(right(after, 10), -0.0625f, 1e-4f);
}

TEST(PhSignalNodesTest, AFormulaReadsAndWritesATable) {
  auto table = std::make_shared<PhTableResource>();
  table->setTable("y, z\n0, 5\n1, 5\n4, 5\n9, 5\n");
  Patch patch;
  auto *formula = patch.add<PhSignalFormulaNode>();
  formula->setTable(table);
  EXPECT_EQ(formula->status().severity, PhSeverity::Ok) << "it needs none";
  formula->setExpression("read(in)");
  EXPECT_EQ(formula->status().severity, PhSeverity::Error);
  formula->setColumn("y");
  EXPECT_EQ(formula->status().severity, PhSeverity::Ok);
  patch.wire(patch.in, "out", formula, "in");
  patch.wire(formula, "out", patch.out, "in");
  const auto of = [&](Sound sound) {
    patch.compile();
    return patch.play(std::move(sound));
  };
  EXPECT_EQ(of({0, 1, 2, 3, 1.5f, 3.5f, 4, -1}),
            (Sound{0, 1, 4, 9, 2.5f, 4.5f, 0, 9}));
  formula->setWrap(false);
  EXPECT_EQ(of({0, 1, 2, 3, 1.5f, 3.5f, 4, -1}),
            (Sound{0, 1, 4, 9, 2.5f, 9, 9, 0}));

  EXPECT_FALSE(formula->isListener());
  formula->setExpression("in >= 0 ? write(in, rows) : 0; add(1.75, 1); in");
  EXPECT_TRUE(formula->isListener());
  EXPECT_EQ(formula->inputs().size(), 1u) << "rows is how many there are";
  EXPECT_EQ(of({0, 0, -1, -1}), (Sound{0, 0, -1, -1}));
  formula->process();
  EXPECT_EQ(table->numbers("y"), (std::vector<double>{4, 2, 7, 9}));
  EXPECT_EQ(table->numbers("z"), (std::vector<double>{5, 5, 5, 5}));
  EXPECT_EQ(table->table(), "y, z\n0, 5\n1, 5\n4, 5\n9, 5\n");

  // What is no number, and a row that is none, do no harm.
  formula->setExpression("write(log(-1), 3); write(2, log(-1)); "
                         "write(1e300, 3); add(-0.5, 2); read(1 / in)");
  for (const bool wrap : {false, true}) {
    formula->setWrap(wrap);
    for (const float x : of({0, 1e-30f}))
      EXPECT_TRUE(std::isfinite(x));
  }
  formula->process();
  for (const double number : table->numbers("y"))
    EXPECT_TRUE(std::isfinite(number));
}

// A memory of its own is each voice's; a table is there once for all.
TEST(PhSignalNodesTest, AFormulaWithRowsOfItsOwnIsForAVoice) {
  PhGraphContainer voice;
  auto formula = std::make_shared<PhSignalFormulaNode>();
  formula->setExpression("write(time * sampleRate, in); read(0)");
  formula->setRows(100);
  voice.addNode(formula);
  EXPECT_EQ(phWhyNotVoice(voice), "");
  formula->setTable(std::make_shared<PhTableResource>());
  EXPECT_NE(phWhyNotVoice(voice), "");
  formula->setExpression("read(in)");
  EXPECT_EQ(phWhyNotVoice(voice), "") << "it only reads";
}

// `rows`, `read` and the others are names like any for a formula with no rows.
TEST(PhSignalNodesTest, AFormulaKeepsTheNamesItHad) {
  PhSignalFormulaNode formula;
  formula.setExpression("read * rows + write - add");
  std::vector<std::string> names;
  for (const PhGraphPort *port : formula.inputs())
    names.push_back(port->name());
  EXPECT_EQ(names, (std::vector<std::string>{"read", "rows", "write", "add"}));
  EXPECT_EQ(formula.status().severity, PhSeverity::Ok);
}

TEST(PhSignalNodesTest, RowsAreReadAndWrittenByOperators) {
  auto table = std::make_shared<PhTableResource>();
  table->setTable("y\n0\n10\n20\n30\n");
  Patch patch;
  auto *write = patch.add<PhSignalWriteRowNode>();
  auto *read = patch.add<PhSignalReadRowNode>();
  auto *three = patch.add<PhSignalConstantNode>();
  three->setValue(3.0f);
  for (PhSignalRowsNode *node :
       std::initializer_list<PhSignalRowsNode *>{write, read}) {
    EXPECT_EQ(node->status().severity, PhSeverity::Error);
    node->setTable(table);
    node->setColumn("y");
    EXPECT_EQ(node->status().severity, PhSeverity::Ok);
  }
  patch.wire(patch.in, "out", write, "in");
  patch.wire(three, "out", write, "row"); // no gate, and no one hears it
  patch.wire(patch.in, "out", read, "row");
  patch.wire(read, "out", patch.out, "in");
  EXPECT_EQ(patch.play({0.5f, 0.5f}), (Sound{5, 5}));
  write->process();
  EXPECT_EQ(table->numbers("y"), (std::vector<double>{0, 10, 20, 0.5}));

  auto *gate = patch.add<PhSignalConstantNode>();
  patch.wire(gate, "out", write, "gate");
  patch.compile();
  patch.play({0.25f, 0.25f});
  write->process();
  EXPECT_EQ(table->numbers("y"), (std::vector<double>{0, 10, 20, 0.5}));
  gate->setValue(1.0f);
  write->setAdds(true);
  patch.compile();
  patch.play({0.25f, 0.25f}); // of two channels
  write->process();
  EXPECT_EQ(table->numbers("y"), (std::vector<double>{0, 10, 20, 1}));
}

// --- Listening --------------------------------------------------------------

TEST(PhSignalNodesTest, WhatOnlyListensLeavesTheBusAsItIs) {
  PhGraphContainer container;
  auto in = std::make_shared<PhSignalMixInputNode>();
  auto meter = std::make_shared<PhSignalToValueNode>();
  container.addNode(in);
  container.addNode(meter);
  ASSERT_NE(container.connect(in->findOutput("out"), meter->findInput("in")),
            nullptr);
  EXPECT_EQ(phSignalBuses(container), std::vector<std::string>{""});
  PhSignalChainBuild build = phBuildSignalChain(container, {});
  Sound io(256, 0.5f);
  build.chain->processInterleaved(io.data(), 2, 128);
  EXPECT_EQ(io, Sound(256, 0.5f));
  meter->process();
  EXPECT_NEAR(meter->findOutput("peak")->value().toReal(), 0.5, 1e-6);
  EXPECT_NEAR(meter->findOutput("value")->value().toReal(), 0.5, 1e-6);

  // And a patch that also plays something adds it.
  auto constant = std::make_shared<PhSignalConstantNode>();
  constant->setValue(0.25f);
  auto out = std::make_shared<PhSignalOutputNode>();
  container.addNode(constant);
  container.addNode(out);
  ASSERT_NE(
      container.connect(constant->findOutput("out"), out->findInput("in")),
      nullptr);
  build = phBuildSignalChain(container, {});
  build.chain->processInterleaved(io.data(), 2, 128);
  EXPECT_EQ(io, Sound(256, 0.75f));
}

TEST(PhSignalNodesTest, LoudnessIsMeasured) {
  Patch patch;
  auto *meter = patch.add<PhSignalToValueNode>();
  patch.wire(patch.in, "out", meter, "in");
  patch.play(tone(1000.0f, 0.5f, kRate));
  meter->process();
  EXPECT_NEAR(meter->findOutput("rms")->value().toReal(), 0.5 / std::sqrt(2.0),
              0.005);
  EXPECT_NEAR(meter->findOutput("peak")->value().toReal(), 0.5, 0.005);
  patch.play(kRate / 10);
  meter->process();
  EXPECT_LT(meter->findOutput("peak")->value().toReal(), 1e-6)
      << "since the last look";
}

TEST(PhSignalNodesTest, ACrossingBetweenTwoFramesIsSeen) {
  Patch patch;
  auto *threshold = patch.add<PhSignalThresholdNode>();
  patch.wire(patch.in, "out", threshold, "in");
  Sound sound(4096, 0.0f);
  sound[2000] = 1.0f; // one sample
  patch.play(sound);
  threshold->process();
  EXPECT_EQ(threshold->findOutput("rose")->revision(), 1u);
  EXPECT_EQ(threshold->findOutput("fell")->revision(), 1u);
  EXPECT_FALSE(threshold->findOutput("above")->value().toBool());
  // Between the two levels it is as it was.
  patch.play(256, 0.45f);
  threshold->process();
  EXPECT_FALSE(threshold->findOutput("above")->value().toBool());
  patch.play(256, 0.6f);
  patch.play(256, 0.45f);
  threshold->process();
  EXPECT_TRUE(threshold->findOutput("above")->value().toBool());
}

// --- In a graph that plays --------------------------------------------------

class PhSignalPlayingTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->outputDevice());
    ASSERT_NE(device, nullptr);
    channels = static_cast<size_t>(device->format().channels);
    rate = device->format().sampleRate;
  }
  void TearDown() override {
    scene.stop();
    scene.unload();
    device->pump(4096);
  }

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    scene.graph().addNode(std::move(node));
    return raw;
  }
  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_TRUE(
        scene.graph().connect(from->findOutput(output), to->findInput(input)));
  }
  void run() {
    scene.load();
    scene.start();
    scene.update(0.01);
  }
  // One frame of the graph, and `frames` of sound: the first channel.
  Sound step(int frames) {
    scene.update(0.01);
    device->pump(frames);
    Sound heard;
    for (int f = 0; f < frames; ++f)
      heard.push_back(device->buffer()[static_cast<size_t>(f) * channels]);
    return heard;
  }

  // A clip that says where it is: each frame is its number, in thousandths.
  std::shared_ptr<PhAudioClipResource> counting(int frames, int sampleRate) {
    auto samples = std::make_shared<std::vector<float>>();
    for (int f = 0; f < frames; ++f)
      samples->push_back(static_cast<float>(f) / 1000.0f);
    auto resource = std::make_shared<PhAudioClipResource>();
    resource->setClip(
        std::make_shared<PhAudioClip>(std::move(samples), 1, sampleRate));
    return resource;
  }

  PhGraphScene scene;
  PhNullAudioDevice *device = nullptr;
  size_t channels = 2;
  int rate = 48000;
};

TEST_F(PhSignalPlayingTest, AClipIsPlayedAndRunsOut) {
  const auto clip = counting(1000, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  const Sound heard = step(600);
  for (int f = 0; f < 600; ++f)
    ASSERT_NEAR(heard[f], f / 1000.0f, 1e-4f) << f;
  scene.update(0.01);
  EXPECT_TRUE(player->findOutput("playing")->value().toBool());
  EXPECT_NEAR(player->findOutput("position")->value().toReal(), 600.0 / rate,
              1e-6);

  const Sound rest = step(2000);
  EXPECT_NEAR(rest[399], 0.999f, 1e-4f);
  EXPECT_FLOAT_EQ(rest[1999], 0.0f);
  EXPECT_LT(std::abs(rest[400] - rest[399]), 0.02f) << "no click at the end";
  scene.update(0.01);
  EXPECT_FALSE(player->findOutput("playing")->value().toBool());
  EXPECT_EQ(player->findOutput("ended")->revision(), 1u);
}

TEST_F(PhSignalPlayingTest, AClipGoesRoundAPartOfItself) {
  const auto clip = counting(1000, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  player->setLoop(true);
  player->setLoopStart(200.0f / rate);
  player->setLoopEnd(500.0f / rate);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  const Sound heard = step(1200);
  EXPECT_NEAR(heard[100], 0.1f, 1e-4f) << "what is before it, once";
  EXPECT_NEAR(heard[499], 0.499f, 1e-4f);
  EXPECT_NEAR(heard[500], 0.2f, 1e-4f);
  EXPECT_NEAR(heard[850], 0.25f, 1e-4f);
}

TEST_F(PhSignalPlayingTest, AClipIsPlayedAtAnySpeed) {
  const auto clip = counting(1000, rate / 2);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  Sound heard = step(256);
  EXPECT_NEAR(heard[101], 0.0505f, 1e-4f) << "recorded at half the rate";
  player->setRate(-1.0f);
  heard = step(100);
  EXPECT_NEAR(heard[99] - heard[0], -99.0f / 2000.0f, 1e-3f);
}

TEST_F(PhSignalPlayingTest, AnEditDoesNotStartAClipAgain) {
  const auto clip = counting(4000, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  auto *out = add<PhSignalOutputNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  wire(player, "out", out, "in");
  run();
  step(500);
  wire(add<PhSignalConstantNode>(), "out", out, "in");
  EXPECT_NEAR(step(100)[99], 0.599f, 1e-3f);
}

TEST_F(PhSignalPlayingTest, ASignalReadsAClip) {
  const auto clip = counting(1001, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  auto *place = add<PhSignalConstantNode>();
  place->setValue(0.75f);
  wire(place, "out", player, "scrub");
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  EXPECT_NEAR(step(64)[63], 0.75f, 1e-4f) << "though it is not playing";
}

// How strong a tone is in part of a sound.
float toneIn(const Sound &sound, int from, int frames, double hz, int rate) {
  double re = 0.0, im = 0.0, window = 0.0;
  for (int f = 0; f < frames; ++f) {
    const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * f / frames);
    const double turn = 2.0 * std::numbers::pi * hz * f / rate;
    const double x = sound[static_cast<size_t>(from + f)] * w;
    re += x * std::cos(turn);
    im += x * std::sin(turn);
    window += w;
  }
  return static_cast<float>(2.0 * std::hypot(re, im) / window);
}

std::shared_ptr<PhAudioClipResource> toneClip(double hz, int frames, int rate) {
  auto samples = std::make_shared<std::vector<float>>();
  for (int f = 0; f < frames; ++f)
    samples->push_back(static_cast<float>(
        0.5 * std::sin(2.0 * std::numbers::pi * hz * f / rate)));
  auto resource = std::make_shared<PhAudioClipResource>();
  resource->setClip(std::make_shared<PhAudioClip>(std::move(samples), 1, rate));
  return resource;
}

TEST_F(PhSignalPlayingTest, AsRecordedAClipThatKeepsItsPitchIsTheClip) {
  const auto clip = counting(9000, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  player->setKeepPitch(true);
  player->setVolume(0.1f);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  const Sound heard = step(6000);
  for (int f = 0; f < 6000; ++f)
    ASSERT_NEAR(heard[f], f / 10000.0f, 1e-3f) << f;
}

TEST_F(PhSignalPlayingTest, AClipAtAnotherSpeedKeepsItsPitch) {
  const auto clip = toneClip(440.0, rate * 2, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setLoop(true);
  player->setPlayOnStart(true);
  player->setKeepPitch(true);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  for (const float speed : {0.25f, 0.5f, 1.7f, 0.0f, -1.0f}) {
    player->setRate(speed);
    step(6000);
    const Sound heard = step(12000);
    EXPECT_NEAR(toneIn(heard, 0, 12000, 440.0, rate), 0.5f, 0.04f) << speed;
    if (std::abs(speed) != 1.0f)
      EXPECT_LT(toneIn(heard, 0, 12000, 440.0 * speed, rate), 0.03f) << speed;
  }
}

TEST_F(PhSignalPlayingTest, AClipIsHeardHigherAtTheSameSpeed) {
  const auto clip = toneClip(440.0, rate, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  player->setKeepPitch(true);
  player->setPitch(7.0f);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  const Sound heard = step(24000);
  EXPECT_NEAR(toneIn(heard, 4000, 16000, 440.0 * std::exp2(7.0 / 12.0), rate),
              0.5f, 0.04f);
  EXPECT_LT(toneIn(heard, 4000, 16000, 440.0, rate), 0.02f);
  scene.update(0.01);
  EXPECT_NEAR(player->findOutput("position")->value().toReal(), 0.5, 1e-3);
}

TEST_F(PhSignalPlayingTest, AClipGoesAsFastAsTheMusic) {
  const auto clip = counting(48000, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  player->setPlayOnStart(true);
  player->setTempo(60.0f);
  player->setVolume(0.1f);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  const Sound heard = step(4000);
  // The music is at 120 unless it is told otherwise.
  EXPECT_NEAR(heard[3999] - heard[0], 2.0f * 3999.0f / 10000.0f, 1e-3f);
}

TEST_F(PhSignalPlayingTest, WhatIsRecordedIsWhatWasHeard) {
  const auto folder =
      std::filesystem::temp_directory_path() / "PhSignalNodesTest-recorder";
  std::filesystem::remove_all(folder);
  auto *tone = add<PhSignalPhasorNode>();
  tone->setFrequency(static_cast<float>(rate) / 1000.0f);
  auto *recorder = add<PhSignalRecorderNode>();
  recorder->setPath((folder / "take-{}.wav").string());
  wire(tone, "out", recorder, "in"); // and to nothing else
  run();
  step(100);
  recorder->findInput("start")->setValue(uint64_t{1});
  scene.update(0.01);
  EXPECT_TRUE(recorder->isRecording());
  for (int i = 0; i < 10; ++i)
    step(500);
  recorder->findInput("stop")->setValue(uint64_t{1});
  scene.update(0.01);
  EXPECT_FALSE(recorder->isRecording());
  EXPECT_EQ(recorder->findOutput("done")->revision(), 1u);

  std::vector<std::filesystem::path> files;
  for (const auto &entry : std::filesystem::directory_iterator(folder))
    files.push_back(entry.path());
  ASSERT_EQ(files.size(), 1u);
  std::ifstream file(files[0], std::ios::binary);
  const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
  file.close(); // Windows removes no file that is open
  PhAudioDecodeResult take;
  ASSERT_TRUE(PhDecodeAudio(reinterpret_cast<const uint8_t *>(bytes.data()),
                            bytes.size(), take));
  EXPECT_EQ(take.channels, 2);
  EXPECT_EQ(take.sampleRate, rate);
  ASSERT_EQ(take.frameCount(), 5000u);
  for (size_t f = 1; f < 5000; ++f) {
    const float step = take.samples[f * 2] - take.samples[(f - 1) * 2];
    ASSERT_NEAR(step - std::floor(step), 0.001f, 1e-4f) << "a gap at " << f;
  }
  std::filesystem::remove_all(folder);
}

// What came before `start` is in it, and `capture` needs no start at all.
TEST_F(PhSignalPlayingTest, WhatCameBeforeIsRecordedAsWell) {
  auto *tone = add<PhSignalPhasorNode>();
  tone->setFrequency(static_cast<float>(rate) / 1000.0f);
  auto *recorder = add<PhSignalRecorderNode>();
  auto clip = std::make_shared<PhAudioClipResource>();
  recorder->setClip(clip);
  recorder->setBefore(0.1);
  const size_t before = static_cast<size_t>(rate) / 10;
  wire(tone, "out", recorder, "in");
  run();
  uint64_t pulses = 0;
  const auto pulse = [&](const char *name) {
    recorder->findInput(name)->setValue(++pulses);
    scene.update(0.01);
  };
  // In one piece, however long it is.
  const auto frames = [&]() -> size_t {
    const auto made = clip->clip();
    if (!made)
      return 0;
    const auto &samples = *made->samples();
    for (size_t f = 1; f < static_cast<size_t>(made->frameCount()); ++f) {
      const float step = samples[f * 2] - samples[(f - 1) * 2];
      EXPECT_NEAR(step - std::floor(step), 0.001f, 1e-4f) << "a gap at " << f;
      if (HasFailure())
        break;
    }
    return static_cast<size_t>(made->frameCount());
  };
  // Less than that has been heard yet.
  step(1000);
  scene.update(0.01);
  pulse("capture");
  EXPECT_EQ(frames(), 1000u);
  EXPECT_FALSE(recorder->isRecording());
  EXPECT_EQ(recorder->findOutput("done")->revision(), 1u);

  // Far longer than is held at once, so it goes round.
  for (int i = 0; i < 600; ++i) {
    step(512);
    scene.update(0.01);
  }
  pulse("start");
  EXPECT_TRUE(recorder->isRecording());
  for (int i = 0; i < 10; ++i) {
    step(500);
    scene.update(0.01);
  }
  pulse("stop");
  EXPECT_EQ(frames(), before + 5000);

  // It goes on being kept while it was recorded, and after.
  pulse("capture");
  EXPECT_EQ(frames(), before);
  EXPECT_EQ(recorder->findOutput("done")->revision(), 3u);

  // The duration counts from the start.
  recorder->setDuration(0.05);
  pulse("start");
  for (int i = 0; i < 10; ++i) {
    step(500);
    scene.update(0.01);
  }
  EXPECT_FALSE(recorder->isRecording());
  EXPECT_EQ(frames(), before + static_cast<size_t>(rate) / 20);

  // With nothing kept there is nothing to capture.
  recorder->setBefore(0.0);
  scene.update(0.01);
  step(500);
  pulse("capture");
  EXPECT_EQ(recorder->findOutput("failed")->revision(), 1u);
}

// --- A loop -----------------------------------------------------------------

TEST_F(PhSignalPlayingTest, ALoopIsRecordedPlayedAndRecordedOver) {
  auto *level = add<PhSignalValueNode>();
  level->setTime(0.0f);
  level->setValue(0.25f);
  auto *looper = add<PhSignalLooperNode>();
  looper->setThrough(false);
  wire(level, "out", looper, "in");
  auto *out = add<PhSignalOutputNode>();
  wire(looper, "out", out, "in");
  run();
  step(256);
  uint64_t pulses = 0;
  const auto press = [&](const char *name) {
    looper->findInput(name)->setValue(++pulses);
  };
  const auto state = [&] {
    scene.update(0.01);
    return looper->findOutput("state")->value().toString();
  };
  EXPECT_EQ(state(), "Empty");
  press("record");
  EXPECT_FLOAT_EQ(step(4096)[4000], 0.0f);
  EXPECT_EQ(state(), "Recording");
  EXPECT_TRUE(looper->findOutput("recording")->value().toBool());
  press("record");
  EXPECT_NEAR(step(4096)[2000], 0.25f, 1e-4f);
  EXPECT_EQ(state(), "Playing");
  EXPECT_NEAR(looper->findOutput("length")->value().toReal(), 4096.0 / rate,
              1e-9);
  EXPECT_EQ(looper->findOutput("began")->revision(), 1u);
  press("record");
  EXPECT_EQ(looper->findOutput("undos")->value().toReal(), 0.0);
  step(4096);
  press("record");
  EXPECT_NEAR(step(4096)[2000], 0.5f, 1e-4f);
  EXPECT_EQ(state(), "Playing");
  EXPECT_EQ(looper->findOutput("undos")->value().toReal(), 1.0);
  press("undo");
  EXPECT_NEAR(step(4096)[2000], 0.25f, 1e-4f);

  // Something else is wired, and it plays on.
  auto *gain = add<PhSignalGainNode>();
  wire(looper, "phase", gain, "in");
  auto *also = add<PhSignalOutputNode>();
  also->setBus("Loop Phase");
  wire(gain, "out", also, "in");
  EXPECT_NEAR(step(4096)[2000], 0.25f, 1e-4f);
  EXPECT_EQ(state(), "Playing");

  press("stop");
  EXPECT_FLOAT_EQ(step(4096)[2000], 0.0f);
  EXPECT_EQ(state(), "Stopped");
  press("play");
  EXPECT_NEAR(step(4096)[2000], 0.25f, 1e-4f);
  press("clear");
  EXPECT_FLOAT_EQ(step(4096)[2000], 0.0f);
  EXPECT_EQ(state(), "Empty");

  // Nothing of it is left for the next run.
  press("record");
  step(4096);
  press("record");
  step(4096);
  scene.stop();
  scene.start();
  scene.update(0.01);
  EXPECT_FLOAT_EQ(step(4096)[2000], 0.0f);
  EXPECT_EQ(state(), "Empty");
}

TEST(PhSignalNodesTest, ALooperIsForTheWholeMix) {
  PhGraphContainer voice;
  auto looper = std::make_shared<PhSignalLooperNode>();
  voice.addNode(looper);
  EXPECT_NE(phWhyNotVoice(voice), "");
  EXPECT_EQ(looper->outputPortChannels(0, std::array{6, 1}, 2), 6);
  EXPECT_EQ(looper->outputPortChannels(1, std::array{6, 1}, 2), 1);
}

// --- To an Audio Clip and to a Table ----------------------------------------

TEST_F(PhSignalPlayingTest, WhatIsRecordedToAClipIsPlayedAtOnce) {
  auto clip = std::make_shared<PhAudioClipResource>();
  auto *tone = add<PhSignalPhasorNode>();
  tone->setFrequency(static_cast<float>(rate) / 1000.0f);
  auto *recorder = add<PhSignalRecorderNode>();
  recorder->setClip(clip);
  recorder->setChannels(1);
  recorder->setDuration(1234.0 / rate);
  wire(tone, "out", recorder, "in");
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  wire(player, "out", add<PhSignalOutputNode>(), "in");
  run();
  step(100);
  recorder->findInput("start")->setValue(uint64_t{1});
  for (int i = 0; i < 3; ++i) {
    step(500);
    EXPECT_TRUE(recorder->isRecording());
    EXPECT_EQ(clip->frameCount(), 0) << "not before it is done";
  }
  scene.update(0.01);
  EXPECT_FALSE(recorder->isRecording());
  EXPECT_EQ(recorder->findOutput("done")->revision(), 1u);
  EXPECT_NEAR(recorder->findOutput("duration")->value().toReal(), 1234.0 / rate,
              1e-9);
  ASSERT_EQ(clip->frameCount(), 1234) << "to the sample";
  EXPECT_EQ(clip->channels(), 1);
  const auto take = clip->clip()->samples();
  for (size_t f = 1; f < take->size(); ++f) {
    const float up = (*take)[f] - (*take)[f - 1];
    ASSERT_NEAR(up - std::floor(up), 0.001f, 1e-4f) << "a gap at " << f;
  }

  player->transport()->play();
  const Sound heard = step(1234);
  // Past the moment in which it comes in without a click.
  for (size_t f = 480; f < heard.size(); ++f)
    ASSERT_NEAR(heard[f], (*take)[f], 1e-4f) << f;

  // Until stop, and it says how long that was.
  recorder->setDuration(0.0);
  recorder->findInput("start")->setValue(uint64_t{2});
  step(300);
  recorder->findInput("stop")->setValue(uint64_t{1});
  scene.update(0.01);
  EXPECT_EQ(clip->frameCount(), 300);
  EXPECT_NEAR(recorder->findOutput("duration")->value().toReal(), 300.0 / rate,
              1e-9);
}

TEST_F(PhSignalPlayingTest, AClipOfAFileIsThatFileAgain) {
  const auto folder =
      std::filesystem::temp_directory_path() / "PhSignalNodesTest-clip";
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  const auto path = folder / "own.wav";
  {
    const std::vector<float> samples(777, 0.25f);
    PhWavFile file;
    ASSERT_TRUE(file.open(path.string(), 1, rate));
    ASSERT_TRUE(file.write(samples.data(), samples.size()));
    ASSERT_TRUE(file.close());
  }
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setSourcePath(path.string());
  clip->load();
  const auto isLoaded = [&](int frames) {
    for (int i = 0; i < 500 && clip->frameCount() != frames; ++i) {
      PhEngine::instance().update();
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    return clip->frameCount() == frames;
  };
  ASSERT_TRUE(isLoaded(777));

  auto *recorder = add<PhSignalRecorderNode>();
  recorder->setClip(clip);
  wire(add<PhSignalOscillatorNode>(), "out", recorder, "in");
  run();
  recorder->findInput("start")->setValue(uint64_t{1});
  step(200);
  recorder->findInput("stop")->setValue(uint64_t{1});
  scene.update(0.01);
  EXPECT_EQ(clip->frameCount(), 200);
  // One that is not finished is none.
  recorder->findInput("start")->setValue(uint64_t{2});
  step(100);
  scene.stop();
  EXPECT_TRUE(isLoaded(777));
  std::filesystem::remove_all(folder);
}

TEST_F(PhSignalPlayingTest, SoundIsWrittenToATableRowByRow) {
  auto table = std::make_shared<PhTableResource>(); // with nothing in it
  const auto clip = counting(4000, rate);
  auto *player = add<PhSignalClipPlayerNode>();
  player->setClip(clip);
  auto *write = add<PhSignalTableWriteNode>();
  write->setTable(table);
  write->setColumn("loud");
  write->setRows(100);
  write->setDuration(1000.0f / static_cast<float>(rate)); // ten to a row
  wire(player, "out", write, "in");
  run();
  EXPECT_EQ(write->status().severity, PhSeverity::Ok);
  step(100);
  EXPECT_EQ(table->rowCount(), 0) << "nothing was asked for";

  const auto pass = [&](uint64_t time) {
    player->transport()->stop();
    step(4800); // it goes out without a click
    player->transport()->play();
    write->findInput("start")->setValue(time);
    step(450);
    scene.update(0.01);
    EXPECT_TRUE(write->findOutput("writing")->value().toBool());
    EXPECT_NEAR(write->findOutput("position")->value().toReal(), 0.45, 1e-6);
    step(1000);
    scene.update(0.01);
    EXPECT_FALSE(write->findOutput("writing")->value().toBool());
    EXPECT_EQ(write->findOutput("done")->revision(), time);
    return table->numbers("loud");
  };
  auto rows = pass(1);
  ASSERT_EQ(rows.size(), 100u);
  for (size_t row = 0; row < rows.size(); ++row)
    ASSERT_NEAR(rows[row], (static_cast<double>(row) * 10 + 9) / 1000, 1e-5)
        << row;
  write->setKeep(PhTableKeep::Mean);
  rows = pass(2);
  for (size_t row = 0; row < rows.size(); ++row)
    ASSERT_NEAR(rows[row], (static_cast<double>(row) * 10 + 4.5) / 1000, 1e-5)
        << row;

  // More rows than there are samples: a line through all of them.
  write->setKeep(PhTableKeep::Last);
  write->setRows(3000);
  scene.update(0.01);
  rows = pass(3);
  ASSERT_EQ(rows.size(), 3000u);
  for (size_t row = 0; row < 2997; ++row)
    ASSERT_NEAR(rows[row], static_cast<double>(row) / 3000.0, 1e-4) << row;
  EXPECT_NEAR(rows.back(), 0.999, 1e-4);
}

TEST_F(PhSignalPlayingTest, ATurnOfAToneIsAWaveform) {
  auto table = std::make_shared<PhTableResource>();
  auto *tone = add<PhSignalOscillatorNode>();
  tone->setFrequency(441.0f);
  tone->setAmplitude(0.5f);
  auto *where = add<PhSignalPhasorNode>();
  where->setFrequency(441.0f);
  auto *write = add<PhSignalTableWriteNode>();
  write->setTable(table);
  write->setColumn("y");
  write->setRows(512);
  write->setWriteOnStart(true);
  wire(tone, "out", write, "in");
  wire(where, "out", write, "at");
  // Read back as fast, it is the tone.
  auto *read = add<PhSignalTableNode>();
  read->setTable(table);
  read->setColumn("y");
  read->setWrap(true);
  wire(where, "out", read, "at");
  wire(read, "out", add<PhSignalOutputNode>(), "in");
  run();
  for (int i = 0; i < 4; ++i)
    step(1000);
  EXPECT_EQ(write->findOutput("done")->revision(), 0u) << "it has no end";
  const auto turn = table->numbers("y");
  ASSERT_EQ(turn.size(), 512u);
  for (size_t row = 0; row < turn.size(); ++row)
    ASSERT_NEAR(turn[row],
                0.5 * std::sin(2.0 * std::numbers::pi *
                               (static_cast<double>(row) + 0.5) / 512.0),
                0.02)
        << row;
  const Sound heard = step(4000);
  float loudest = 0.0f;
  for (const float x : heard)
    loudest = std::max(loudest, std::abs(x));
  EXPECT_NEAR(loudest, 0.5f, 0.01f);

  // Nothing more after stop.
  write->findInput("stop")->setValue(uint64_t{1});
  step(100);
  step(100);
  tone->setAmplitude(0.1f);
  step(2000);
  scene.update(0.01);
  EXPECT_NEAR(std::ranges::max(table->numbers("y")), 0.5, 0.01);
}

TEST_F(PhSignalPlayingTest, ATableIsWrittenOnlyWhereItIsToBe) {
  auto table = std::make_shared<PhTableResource>();
  table->setTable("name, y\na, 7\nb, 7\nc, 7\nd, 7\n");
  auto *in = add<PhSignalConstantNode>();
  in->setValue(-0.5f);
  auto *where = add<PhSignalConstantNode>();
  where->setValue(0.5f); // the third of four
  auto *gate = add<PhSignalConstantNode>();
  gate->setValue(0.0f);
  auto *write = add<PhSignalTableWriteNode>();
  write->setTable(table);
  write->setColumn("y");
  write->setWriteOnStart(true);
  wire(in, "out", write, "in");
  wire(where, "out", write, "at");
  wire(gate, "out", write, "gate");
  run();
  const auto after = [&] {
    // The constants take a moment to get there.
    step(4000);
    scene.update(0.01);
    return table->numbers("y");
  };
  EXPECT_EQ(after(), (std::vector<double>{7, 7, 7, 7})) << "the gate is shut";
  gate->setValue(1.0f);
  EXPECT_EQ(after(), (std::vector<double>{7, 7, -0.5, 7}));
  EXPECT_EQ(table->value(2, "name").toString(), "c");

  // Rows that are taken away stay away, and what is no more is said.
  table->removeRow(0);
  table->removeRow(0);
  EXPECT_EQ(after().size(), 2u);
  write->setColumn("gone");
  after();
  EXPECT_EQ(write->status().severity, PhSeverity::Error);
  EXPECT_EQ(table->columns().size(), 2u);
  table->clear();
  write->setColumn("y");
  after();
  EXPECT_EQ(write->status().severity, PhSeverity::Warning);
  EXPECT_EQ(table->rowCount(), 0);
  EXPECT_EQ(table->table(), "name, y\na, 7\nb, 7\nc, 7\nd, 7\n")
      << "what it starts with is as it was";
}

// All that play one column have the same numbers, and what the graph writes
// there meanwhile and what the sound writes do not undo one another.
TEST_F(PhSignalPlayingTest, WhatAFormulaWritesIsHeardByAll) {
  auto table = std::make_shared<PhTableResource>();
  std::string text = "y\n";
  for (int row = 0; row < 1000; ++row)
    text += "0\n";
  table->setTable(text);
  auto *formula = add<PhSignalFormulaNode>();
  formula->setExpression(
      "time * sampleRate % rows >= 500 ? write(time * sampleRate, 0.5) : 0");
  formula->setTable(table);
  formula->setColumn("y");
  auto *where = add<PhSignalPhasorNode>();
  where->setFrequency(static_cast<float>(rate) / 1000.0f);
  auto *read = add<PhSignalTableNode>();
  read->setTable(table);
  read->setColumn("y");
  wire(where, "out", read, "at");
  wire(read, "out", add<PhSignalOutputNode>(), "in");
  run();
  const uint64_t once = formula->processorSignature();
  table->setValue(7, "y", PhVariant(0.25));
  for (int i = 0; i < 5; ++i) {
    step(500);
    if (i == 2)
      table->setValue(600, "y", PhVariant(0.125));
  }
  scene.update(0.01);
  const auto now = table->numbers("y");
  EXPECT_DOUBLE_EQ(now[7], 0.25);
  EXPECT_DOUBLE_EQ(now[8], 0.0);
  EXPECT_DOUBLE_EQ(now[499], 0.0);
  EXPECT_DOUBLE_EQ(now[500], 0.5);
  EXPECT_DOUBLE_EQ(now[600], 0.5) << "written over since";
  EXPECT_DOUBLE_EQ(now[999], 0.5);
  EXPECT_FLOAT_EQ(std::ranges::max(step(1000)), 0.5f);
  EXPECT_EQ(formula->processorSignature(), once) << "never another chain";

  // Another run begins with what the table does.
  scene.stop();
  PhTableResource::sceneStopped();
  table->reset();
  formula->setExpression("0");
  scene.start();
  step(2000); // what was heard before goes out without a click
  EXPECT_FLOAT_EQ(std::ranges::max(step(1000)), 0.0f);
  EXPECT_FLOAT_EQ(std::ranges::max(table->numbers("y")), 0.0);
}

TEST_F(PhSignalPlayingTest, AFormulaWithATableIsSaved) {
  auto *formula = add<PhSignalFormulaNode>();
  formula->setExpression("write(a, b); read(a - 1)");
  formula->setColumn("y");
  formula->setRows(48000);
  formula->setWrap(false);
  auto *write = add<PhSignalWriteRowNode>();
  write->setAdds(true);
  write->setColumn("z");
  const PhArchive saved = PhGraphArchive::saveGraph(scene.graph());
  PhGraphScene opened;
  ASSERT_TRUE(PhGraphArchive::loadGraph(opened.graph(), saved));
  int found = 0;
  for (PhGraphNode *node : opened.graph().nodes()) {
    if (const auto *again = dynamic_cast<PhSignalFormulaNode *>(node)) {
      ++found;
      EXPECT_EQ(again->inputs().size(), 2u);
      EXPECT_EQ(again->column(), "y");
      EXPECT_EQ(again->rows(), 48000);
      EXPECT_FALSE(again->wrap());
    }
    if (const auto *again = dynamic_cast<PhSignalWriteRowNode *>(node)) {
      ++found;
      EXPECT_TRUE(again->adds());
      EXPECT_EQ(again->column(), "z");
      EXPECT_TRUE(again->wrap());
    }
  }
  EXPECT_EQ(found, 2);
}

TEST_F(PhSignalPlayingTest, AWavetableIsSaved) {
  auto *table = add<PhSignalWavetableNode>();
  table->setRowLength(0);
  table->setRows(64);
  table->setStart(0.5f);
  table->setEnd(1.25f);
  table->setFrequency(55.0f);
  table->setRowPosition(0.75f);
  table->setBlend(false);
  table->setAmplitude(0.25f);
  const PhArchive saved = PhGraphArchive::saveGraph(scene.graph());
  PhGraphScene opened;
  ASSERT_TRUE(PhGraphArchive::loadGraph(opened.graph(), saved));
  int found = 0;
  for (PhGraphNode *node : opened.graph().nodes())
    if (const auto *again = dynamic_cast<PhSignalWavetableNode *>(node)) {
      ++found;
      EXPECT_EQ(again->rowLength(), 0);
      EXPECT_EQ(again->rows(), 64);
      EXPECT_FLOAT_EQ(again->start(), 0.5f);
      EXPECT_FLOAT_EQ(again->end(), 1.25f);
      EXPECT_FLOAT_EQ(again->frequency(), 55.0f);
      EXPECT_FLOAT_EQ(again->rowPosition(), 0.75f);
      EXPECT_FALSE(again->blend());
      EXPECT_FLOAT_EQ(again->amplitude(), 0.25f);
    }
  EXPECT_EQ(found, 1);
}

TEST_F(PhSignalPlayingTest, AnInputNobodyChoseIsSilent) {
  auto *input = add<PhSignalDeviceInputNode>();
  wire(input, "out", add<PhSignalOutputNode>(), "in");
  run();
  EXPECT_FLOAT_EQ(step(64)[63], 0.0f);
  input->setInput(
      PhRef<PhMicrophoneResource>(std::make_shared<PhMicrophoneResource>()));
  EXPECT_FLOAT_EQ(step(64)[63], 0.0f);
}

// Saved and opened again, a node has the pins it was told to have, once, and
// their wires.
TEST_F(PhSignalPlayingTest, PinsThatWereMadeAreSaved) {
  auto *merge = add<PhSignalMergeNode>();
  merge->setSources(4);
  auto *formula = add<PhSignalFormulaNode>();
  formula->setExpression("x + y");
  auto *constant = add<PhSignalConstantNode>();
  wire(constant, "out", merge, "4");
  wire(constant, "out", formula, "y");
  const PhArchive saved = PhGraphArchive::saveGraph(scene.graph());

  PhGraphScene opened;
  ASSERT_TRUE(PhGraphArchive::loadGraph(opened.graph(), saved));
  size_t wires = 0;
  for (PhGraphNode *node : opened.graph().nodes()) {
    if (auto *again = dynamic_cast<PhSignalMergeNode *>(node))
      EXPECT_EQ(again->inputs().size(), 4u);
    if (auto *again = dynamic_cast<PhSignalFormulaNode *>(node))
      EXPECT_EQ(again->inputs().size(), 2u);
  }
  for (PhGraphConnection *connection :
       opened.graph().rootContainer().connections())
    wires += connection->fromPort() && connection->toPort() ? 1 : 0;
  EXPECT_EQ(wires, 2u);
}

TEST_F(PhSignalPlayingTest, AHalfTypedFormulaGoesOnWithTheLast) {
  auto *formula = add<PhSignalFormulaNode>();
  auto *constant = add<PhSignalConstantNode>();
  constant->setValue(0.5f);
  wire(constant, "out", formula, "in");
  wire(formula, "out", add<PhSignalOutputNode>(), "in");
  run();
  EXPECT_FLOAT_EQ(step(64)[63], 0.25f);
  formula->setExpression("in * ");
  EXPECT_EQ(formula->status().severity, PhSeverity::Error);
  EXPECT_FLOAT_EQ(step(1024)[1023], 0.25f);
  formula->setExpression("vec2(in, 1)");
  EXPECT_EQ(formula->status().severity, PhSeverity::Error);
  formula->setExpression("in * @Slider.value");
  EXPECT_EQ(formula->status().severity, PhSeverity::Error);
  EXPECT_FLOAT_EQ(step(1024)[1023], 0.25f);
  formula->setExpression("in * 0.2");
  EXPECT_FLOAT_EQ(step(1024)[1023], 0.1f);
}

TEST_F(PhSignalPlayingTest, AnInputIsHeardWhereThePatchSendsIt) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  auto rack = std::make_shared<FakeBackend>("rack", "iface");
  rack->hardwareChannels = 4;
  server->registerBackend(rack);
  auto microphone = std::make_shared<PhMicrophoneResource>();
  microphone->setChannel(2);
  server->setInputDevices({{microphone->id(), "rack:iface"}});

  auto *input = add<PhSignalDeviceInputNode>();
  input->setInput(PhRef<PhMicrophoneResource>(microphone));
  auto *half = add<PhSignalGainNode>();
  half->setGain(0.5f);
  wire(input, "out", half, "in");
  wire(half, "out", add<PhSignalOutputNode>(), "in");
  run();
  step(64);
  ASSERT_NE(rack->last, nullptr);
  for (int i = 0; i < 4; ++i) {
    auto &captured = rack->last->buffer();
    captured.resize(1024 * 4);
    for (size_t s = 0; s < captured.size(); ++s)
      captured[s] = 0.1f * static_cast<float>(s % 4 + 1);
    rack->last->pump(1024);
  }
  const float level = 0.1f * static_cast<float>(microphone->channel() + 1);
  EXPECT_NEAR(step(512)[511], level * 0.5f, 1e-3f);

  scene.stop();
  EXPECT_EQ(rack->openCount(), 0) << "nobody listens any more";
  server->setInputDevices({});
  server->unregisterBackend("rack");
}

// Every signal node there is, a plugin's too, with every number it has at one
// end or the other: what comes out is a number, and after something that is
// none has come in, it is one again.
TEST_F(PhSignalPlayingTest, NoSettingAndNoSoundBreaksANode) {
  int tried = 0;
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(
           PhTypeRegistry::findType("GraphNode"))) {
    if (type->isAbstract() || type->constructorCount() == 0)
      continue;
    for (int ends = 0; ends < 4; ++ends) {
      PhGraphScene scene;
      auto *node = dynamic_cast<PhSignalGraphNode *>(
          scene.graph().createNode(type->name()));
      if (!node || node->signalRole() != PhSignalRole::Processor)
        break;
      const std::string name =
          std::format("{} with ends {}", type->name(), ends);
      ++tried;
      int index = 0;
      for (const PhPropertyInfo &property : type->properties()) {
        if (property.meta(PhMeta::Min) >= property.meta(PhMeta::Max) ||
            property.isReadOnly())
          continue;
        const bool up = ends < 2 ? ends == 1 : (index++ + ends) % 2 == 0;
        property.trySetValue(node,
                             property.meta(up ? PhMeta::Max : PhMeta::Min));
      }
      auto *in = static_cast<PhSignalMixInputNode *>(
          scene.graph().createNode("SignalMixInputNode"));
      auto *out = static_cast<PhSignalOutputNode *>(
          scene.graph().createNode("SignalOutputNode"));
      PhGraphPort *heard = nullptr;
      for (PhGraphPort *port : node->allPorts()) {
        if (port->isExec() || port->dataType() != "signal")
          continue;
        if (port->isInput())
          scene.graph().connect(in->findOutput("out"), port);
        else if (!heard)
          heard = port;
      }
      if (!heard)
        continue; // a listener
      ASSERT_TRUE(scene.graph().connect(heard, out->findInput("in"))) << name;
      PhAudioProcessSetup setup;
      setup.sampleRate = kRate;
      PhSignalChainBuild build =
          phBuildSignalChain(scene.graph().rootContainer(), setup);
      ASSERT_TRUE(build.chain) << name << ": " << build.error;

      const auto pass = [&](Sound sound) {
        build.chain->processInterleaved(sound.data(), 2,
                                        static_cast<int>(sound.size() / 2));
        return sound;
      };
      for (int i = 0; i < 4; ++i)
        for (float x : pass(tone(3000.0f, 1.0f, 4096)))
          ASSERT_TRUE(std::isfinite(x) && std::abs(x) < 1e6f) << name;
      Sound broken = tone(3000.0f, 1.0f, 256);
      broken[100] = broken[101] = std::numeric_limits<float>::quiet_NaN();
      broken[200] = broken[201] = std::numeric_limits<float>::infinity();
      pass(broken);
      pass(tone(3000.0f, 0.5f, kRate * 3));
      for (float x : pass(tone(3000.0f, 0.5f, 4096)))
        ASSERT_TRUE(std::isfinite(x)) << name << " does not get over a NaN";
    }
  }
  EXPECT_GT(tried, 4 * 35);
}

// --- Many channels ----------------------------------------------------------

namespace {

// What each of `channels` is after `frames`, once it has settled.
std::vector<float> channelsOf(Patch &patch, PhGraphNode *from, int channels,
                              int frames = kRate / 10) {
  std::vector<float> values;
  auto *choose = patch.add<PhSignalChooseNode>();
  patch.wire(from, "out", choose, "in");
  patch.wire(choose, "out", patch.out, "in");
  for (int c = 0; c < channels; ++c) {
    choose->setChannels(std::format("{} 0", c + 1));
    patch.compile();
    values.push_back(left(patch.play(frames), frames - 1));
  }
  return values;
}

} // namespace

TEST(PhSignalNodesTest, ValuesAreLaidOutOverChannels) {
  const auto laid = [](PhSignalSpreadPattern pattern, int seed = 1) {
    Patch patch;
    auto *spread = patch.add<PhSignalSpreadNode>();
    spread->setChannels(3);
    spread->setPattern(pattern);
    spread->setValue(60.0f);
    spread->setAmount(1.0f);
    spread->setSeed(seed);
    auto *more = patch.add<PhSignalConstantNode>();
    more->setValue(40.0f);
    patch.wire(more, "out", spread, "in");
    return channelsOf(patch, spread, 3);
  };
  using Pattern = PhSignalSpreadPattern;
  const auto near = [](const std::vector<float> &got,
                       const std::vector<float> &wanted) {
    for (size_t i = 0; i < wanted.size(); ++i)
      EXPECT_NEAR(got[i], wanted[i], 1e-2) << i;
  };
  near(laid(Pattern::Same), {100.0f, 100.0f, 100.0f});
  near(laid(Pattern::Steps), {100.0f, 101.0f, 102.0f});
  near(laid(Pattern::Even), {99.5f, 100.0f, 100.5f});
  near(laid(Pattern::Harmonics), {100.0f, 200.0f, 300.0f});
  const auto chance = laid(Pattern::Random);
  for (const float value : chance)
    EXPECT_NEAR(value, 100.0f, 1.0f);
  EXPECT_NE(chance[0], chance[1]);
  EXPECT_EQ(chance, laid(Pattern::Random)) << "the same each time";
  EXPECT_NE(chance, laid(Pattern::Random, 2));
}

TEST(PhSignalNodesTest, ManyFrequenciesAreManyOscillators) {
  Patch patch;
  auto *spread = patch.add<PhSignalSpreadNode>();
  spread->setChannels(4);
  spread->setPattern(PhSignalSpreadPattern::Harmonics);
  spread->setValue(300.0f);
  auto *oscillator = patch.add<PhSignalOscillatorNode>();
  oscillator->setFrequency(0.0f);
  auto *mixdown = patch.add<PhSignalMixdownNode>();
  mixdown->setChannels(1);
  patch.wire(spread, "out", oscillator, "fm");
  patch.wire(oscillator, "out", mixdown, "in");
  patch.wire(mixdown, "out", patch.out, "in");
  const Sound sound = patch.play(kRate);
  for (const double hz : {300.0, 600.0, 900.0, 1200.0})
    EXPECT_NEAR(strength(sound, hz), 0.25, 0.01) << hz;
  EXPECT_LT(strength(sound, 1500.0), 0.01);
}

TEST(PhSignalNodesTest, AGateForEachChannelIsAnEnvelopeForEach) {
  Patch patch;
  auto *one = patch.add<PhSignalConstantNode>();
  one->setValue(1.0f);
  auto *zero = patch.add<PhSignalConstantNode>();
  zero->setValue(0.0f);
  auto *merge = patch.add<PhSignalMergeNode>();
  auto *envelope = patch.add<PhSignalEnvelopeNode>();
  envelope->setSustain(1.0f);
  patch.wire(one, "out", merge, "1");
  patch.wire(zero, "out", merge, "2");
  patch.wire(merge, "out", envelope, "gate");
  patch.wire(envelope, "out", patch.out, "in");
  const Sound sound = patch.play(kRate);
  EXPECT_FLOAT_EQ(left(sound, kRate - 1), 1.0f);
  EXPECT_FLOAT_EQ(right(sound, kRate - 1), 0.0f);
}

TEST(PhSignalNodesTest, AMixdownLaysChannelsFromFirstToLast) {
  Patch patch;
  auto *spread = patch.add<PhSignalSpreadNode>();
  spread->setChannels(3);
  spread->setPattern(PhSignalSpreadPattern::Steps); // 0, 1 and 2
  auto *mixdown = patch.add<PhSignalMixdownNode>();
  patch.wire(spread, "out", mixdown, "in");
  patch.wire(mixdown, "out", patch.out, "in");
  Sound sound = patch.play(kRate);
  const double each = 1.0 / std::sqrt(3.0);
  const double half = std::numbers::sqrt2 / 2.0;
  EXPECT_NEAR(left(sound, kRate - 1), half * each, 1e-4);
  EXPECT_NEAR(right(sound, kRate - 1), (half + 2.0) * each, 1e-4);
  mixdown->setWidth(0.0f);
  sound = patch.play(kRate);
  EXPECT_NEAR(left(sound, kRate - 1), 3.0 * half * each, 1e-4);
  EXPECT_NEAR(left(sound, kRate - 1), right(sound, kRate - 1), 1e-4);
}

TEST(PhSignalNodesTest, ChannelsAreChosenByNumber) {
  const auto chosen = [](const char *text, int channels) {
    Patch patch;
    auto *spread = patch.add<PhSignalSpreadNode>();
    spread->setChannels(8);
    spread->setPattern(PhSignalSpreadPattern::Steps);
    spread->setValue(1.0f); // each channel is its number
    auto *choose = patch.add<PhSignalChooseNode>();
    choose->setChannels(text);
    EXPECT_EQ(choose->outputChannels(8, 2), channels) << text;
    patch.wire(spread, "out", choose, "in");
    return channelsOf(patch, choose, channels);
  };
  using Numbers = std::vector<float>;
  EXPECT_EQ(chosen("2 1", 2), (Numbers{2, 1}));
  EXPECT_EQ(chosen("1, 3, 5-8", 6), (Numbers{1, 3, 5, 6, 7, 8}));
  EXPECT_EQ(chosen("3-1 0 12", 5), (Numbers{3, 2, 1, 0, 0}));
  EXPECT_EQ(chosen("1 - 3", 3), (Numbers{1, 2, 3}));
  EXPECT_EQ(chosen("", 1), (Numbers{0}));
}

// --- Places -----------------------------------------------------------------

TEST(PhSignalNodesTest, ACrowdIsLaidOutOnAnArc) {
  Patch patch;
  auto *ones = patch.add<PhSignalSpreadNode>();
  ones->setChannels(2);
  ones->setPattern(PhSignalSpreadPattern::Steps); // 0 and 1
  auto *place = patch.add<PhSignalSpatializeNode>();
  patch.wire(ones, "out", place, "in");
  patch.wire(place, "out", patch.out, "in");
  Sound sound = patch.play(kRate);
  EXPECT_NEAR(left(sound, kRate - 1), right(sound, kRate - 1), 1e-4)
      << "one sound, ahead";
  place->setWidth(2.0f * std::numbers::pi_v<float> / 3.0f);
  patch.compile();
  sound = patch.play(kRate);
  EXPECT_NEAR(left(sound, kRate - 1), 0.0f, 1e-4);
  EXPECT_NEAR(right(sound, kRate - 1), std::numbers::sqrt2 / 2.0, 1e-4)
      << "the second is where the right speaker is";
}
