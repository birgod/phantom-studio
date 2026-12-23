// Sound worked on as its frequencies: the Spectral group and what goes in it,
// and what is made of spectra otherwise -- Pitch Shift and Convolution.

#include <audio/PhAudioClip.hpp>
#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioConvolver.hpp>
#include <audio/dsp/PhAudioFft.hpp>
#include <audio/dsp/PhAudioOverlap.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/music/PhVoicesNode.hpp>
#include <graph/nodes/signal/PhSignalConvolutionNode.hpp>
#include <graph/nodes/signal/PhSignalFormulaNode.hpp>
#include <graph/nodes/signal/PhSignalGainNode.hpp>
#include <graph/nodes/signal/PhSignalMeterNodes.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalShiftNodes.hpp>
#include <graph/nodes/signal/PhSpectralNode.hpp>
#include <graph/nodes/signal/PhSpectrumNodes.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;
using Sound = std::vector<float>; // two channels, one after the other

struct Patch {
  PhGraphContainer container;
  std::unique_ptr<PhAudioChain> chain;
  std::string error;
  PhSignalMixInputNode *in = nullptr;
  PhSignalOutputNode *out = nullptr;

  Patch() {
    in = add<PhSignalMixInputNode>();
    out = add<PhSignalOutputNode>();
  }
  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    container.addNode(std::move(node));
    return raw;
  }
  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_NE(container.connect(from->findOutput(output), to->findInput(input)),
              nullptr);
  }
  void compile() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    error = build.error;
    if (!build.chain)
      return;
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  Sound play(Sound sound, int block = 500) {
    if (!chain)
      compile();
    EXPECT_NE(chain, nullptr) << error;
    const int frames = static_cast<int>(sound.size() / 2);
    for (int at = 0; chain && at < frames; at += block)
      chain->processInterleaved(sound.data() + at * 2, 2,
                                std::min(block, frames - at));
    return sound;
  }
};

// The patch, with a Spectral between its input and its output.
struct Within : Patch {
  PhSpectralNode *spectral = nullptr;
  PhGraphInputNode *inside = nullptr;
  PhGraphOutputNode *outside = nullptr;

  Within() {
    spectral = add<PhSpectralNode>();
    wire(in, "out", spectral, "in");
    wire(spectral, "out", out, "in");
    for (PhGraphNode *node : spectral->container().nodes()) {
      if (auto *found = dynamic_cast<PhGraphInputNode *>(node))
        inside = found;
      if (auto *found = dynamic_cast<PhGraphOutputNode *>(node))
        outside = found;
    }
  }
  template <typename T> T *put() {
    return static_cast<T *>(spectral->addNode(std::make_shared<T>()));
  }
  void link(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_NE(spectral->container().connect(from->findOutput(output),
                                            to->findInput(input)),
              nullptr)
        << output << " to " << input;
  }
};

Sound noise(int frames, unsigned seed = 1) {
  std::mt19937 random(seed);
  std::uniform_real_distribution<float> level(-0.5f, 0.5f);
  Sound sound(static_cast<size_t>(frames) * 2);
  std::ranges::generate(sound, [&] { return level(random); });
  return sound;
}
Sound sine(double hertz, double left, double right, int frames) {
  Sound sound;
  for (int f = 0; f < frames; ++f) {
    const double x = std::sin(2.0 * std::numbers::pi * hertz * f / kRate);
    sound.push_back(static_cast<float>(x * left));
    sound.push_back(static_cast<float>(x * right));
  }
  return sound;
}
Sound operator+(Sound a, const Sound &b) {
  for (size_t i = 0; i < a.size(); ++i)
    a[i] += b[i];
  return a;
}

// How much of a frequency there is from a frame on, as an amplitude.
double strength(const Sound &sound, double hertz, int from, int channel = 0) {
  double re = 0.0;
  double im = 0.0;
  const int frames = static_cast<int>(sound.size() / 2);
  double weights = 0.0;
  for (int f = from; f < frames; ++f) {
    const double weight = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi *
                                               (f - from) / (frames - from));
    const double angle = 2.0 * std::numbers::pi * hertz * f / kRate;
    const double x = sound[static_cast<size_t>(f * 2 + channel)] * weight;
    re += x * std::cos(angle);
    im += x * std::sin(angle);
    weights += weight;
  }
  return 2.0 * std::hypot(re, im) / weights;
}
double rms(const Sound &sound, int from, int channel = 0) {
  double sum = 0.0;
  int count = 0;
  for (size_t i = static_cast<size_t>(from * 2 + channel); i < sound.size();
       i += 2, ++count)
    sum += static_cast<double>(sound[i]) * sound[i];
  return std::sqrt(sum / std::max(1, count));
}

// The first, so many frames later, is the second.
void expectLater(const Sound &before, const Sound &after, int frames,
                 float near) {
  float most = 0.0f;
  for (size_t i = 0; i + static_cast<size_t>(frames) * 2 < after.size(); ++i)
    most = std::max(
        most, std::abs(after[i + static_cast<size_t>(frames) * 2] - before[i]));
  EXPECT_LT(most, near);
}

} // namespace

TEST(PhAudioFftTest, GivesWhatThereIsAndGoesBack) {
  PhAudioFft fft(256);
  EXPECT_EQ(fft.size(), 256);
  EXPECT_EQ(PhAudioFft(200).size(), 256) << "the nearest there is above";
  std::vector<float> sound(256);
  for (size_t i = 0; i < sound.size(); ++i)
    sound[i] = static_cast<float>(
        0.25 + std::cos(2.0 * std::numbers::pi * 10.0 * i / 256.0));
  std::vector<std::complex<float>> bins(static_cast<size_t>(fft.bins()));
  fft.forward(sound.data(), bins.data());
  EXPECT_NEAR(bins[0].real(), 64.0f, 1e-3);
  EXPECT_NEAR(bins[10].real(), 128.0f, 1e-3);
  EXPECT_NEAR(std::abs(bins[11]), 0.0f, 1e-3);
  std::vector<float> back(256);
  fft.inverse(bins.data(), back.data());
  for (size_t i = 0; i < sound.size(); ++i)
    ASSERT_NEAR(back[i], sound[i], 1e-5);
}

TEST(PhSpectralTest, WhatIsLeftAsItIsComesOutAsItWas) {
  for (const auto &[size, overlap, block] :
       {std::array{2048, 4, 500}, {512, 2, 64}, {1024, 8, 4000}}) {
    Within patch;
    patch.spectral->setSize(size);
    patch.spectral->setOverlap(overlap);
    patch.link(patch.inside, "in", patch.outside, "out");
    const Sound before = noise(20000);
    const Sound after = patch.play(before, block);
    EXPECT_EQ(patch.error, "");
    expectLater(before, after, size, 2e-5f);
    EXPECT_FLOAT_EQ(after[0], 0.0f);
  }
}

TEST(PhSpectralTest, KeepsTheSizesItCan) {
  PhSpectralNode node;
  node.setSize(1500);
  EXPECT_EQ(node.size(), 2048);
  node.setSize(1);
  EXPECT_EQ(node.size(), 64);
  node.setOverlap(5);
  EXPECT_EQ(node.overlap(), 8);
}

// A filter with an edge as sharp as a bin is wide, drawn by a formula.
TEST(PhSpectralTest, AFormulaOfTheFrequencyIsAFilter) {
  Within patch;
  auto *bins = patch.put<PhSpectrumBinsNode>();
  auto *formula = patch.put<PhSignalFormulaNode>();
  formula->setExpression("frequency > 1000 ? 1 : 0");
  auto *times = patch.put<PhSignalMultiplyNode>();
  patch.link(bins, "frequency", formula, "frequency");
  patch.link(patch.inside, "in", times, "a");
  patch.link(formula, "out", times, "b");
  patch.link(times, "out", patch.outside, "out");
  const Sound after =
      patch.play(sine(700.0, 0.5, 0.0, 30000) + sine(1500.0, 0.25, 0.4, 30000));
  EXPECT_EQ(patch.error, "");
  EXPECT_NEAR(strength(after, 700.0, 6000), 0.0, 1e-3);
  EXPECT_NEAR(strength(after, 1500.0, 6000), 0.25, 1e-3);
  EXPECT_NEAR(strength(after, 1500.0, 6000, 1), 0.4, 1e-3)
      << "each channel by itself";
  EXPECT_NEAR(strength(after, 700.0, 6000, 1), 0.0, 1e-3);
}

// As loud as a sine is, so that a threshold means what it says.
TEST(PhSpectralTest, SplitSaysHowLoudEachFrequencyIsAndJoinPutsItTogether) {
  Within patch;
  auto *split = patch.put<PhSpectrumSplitNode>();
  auto *gate = patch.put<PhSignalFormulaNode>();
  gate->setExpression("m > 0.1 ? m : 0");
  auto *join = patch.put<PhSpectrumJoinNode>();
  patch.link(patch.inside, "in", split, "in");
  patch.link(split, "magnitude", gate, "m");
  patch.link(gate, "out", join, "magnitude");
  patch.link(split, "phase", join, "phase");
  patch.link(join, "out", patch.outside, "out");
  // In the middle of its bin each: 48000 / 2048 apart.
  const double loud = 40.0 * kRate / 2048;
  const double faint = 100.0 * kRate / 2048;
  const Sound after =
      patch.play(sine(loud, 0.25, 0.09, 30000) + sine(faint, 0.09, 0.4, 30000));
  EXPECT_NEAR(strength(after, loud, 6000), 0.25, 0.01);
  EXPECT_NEAR(strength(after, faint, 6000), 0.0, 1e-3);
  EXPECT_NEAR(strength(after, loud, 6000, 1), 0.0, 1e-3);
  EXPECT_NEAR(strength(after, faint, 6000, 1), 0.4, 0.02);
}

TEST(PhSpectralTest, AFrozenSoundGoesOnWhenItHasStopped) {
  Within patch;
  auto *freeze = patch.put<PhSpectrumFreezeNode>();
  patch.link(patch.inside, "in", freeze, "in");
  patch.link(freeze, "out", patch.outside, "out");
  const Sound tone = sine(440.0, 0.3, 0.3, 24000);
  EXPECT_NEAR(strength(patch.play(tone), 440.0, 6000), 0.3, 0.003)
      << "it is let by until then";
  freeze->setFreeze(true);
  patch.play(Sound(8000 * 2, 0.0f));
  const Sound held = patch.play(Sound(48000 * 2, 0.0f));
  EXPECT_NEAR(strength(held, 440.0, 0), 0.3, 0.02);
  EXPECT_NEAR(rms(held, 0), 0.3 / std::numbers::sqrt2, 0.02)
      << "a tone, and nothing beside it";
  freeze->setFreeze(false);
  patch.play(Sound(8000 * 2, 0.0f));
  EXPECT_NEAR(rms(patch.play(Sound(4000 * 2, 0.0f)), 0), 0.0, 1e-6);
}

TEST(PhSpectralTest, SmoothLetsASoundDieAway) {
  Within patch;
  auto *split = patch.put<PhSpectrumSplitNode>();
  auto *smooth = patch.put<PhSpectrumSmoothNode>();
  smooth->setFall(0.5f);
  auto *join = patch.put<PhSpectrumJoinNode>();
  patch.link(patch.inside, "in", split, "in");
  patch.link(split, "magnitude", smooth, "in");
  patch.link(smooth, "out", join, "magnitude");
  patch.link(split, "phase", join, "phase");
  patch.link(join, "out", patch.outside, "out");
  const double middle = 40.0 * kRate / 2048;
  // The phases have to go on for there to be a sound of them.
  patch.play(sine(middle, 0.4, 0.4, 24000));
  Sound faint = sine(middle, 0.0004, 0.0004, 72000);
  const Sound after = patch.play(faint);
  // Two thirds of the way down in half a second.
  const auto at = [&](double seconds) {
    const int from = static_cast<int>(seconds * kRate) + 2048 - 1000;
    return strength(
        Sound(after.begin() + from * 2, after.begin() + (from + 2000) * 2),
        middle, 0);
  };
  EXPECT_NEAR(at(0.6) / at(0.1), std::exp(-1.0), 0.03);
}

TEST(PhSpectralTest, HoldsBackWhatIsSound) {
  const auto why = [](auto made) {
    Within patch;
    patch.link(patch.inside, "in", patch.outside, "out");
    EXPECT_EQ(phWhyNotSpectral(*patch.spectral), "");
    patch.spectral->addNode(made);
    EXPECT_EQ(patch.spectral->status().severity, PhSeverity::Error);
    patch.compile();
    EXPECT_NE(patch.error.find("Spectral"), std::string::npos) << patch.error;
    return phWhyNotSpectral(*patch.spectral);
  };
  EXPECT_NE(why(std::make_shared<PhSignalToValueNode>()), "");
  EXPECT_NE(why(std::make_shared<PhSignalOutputNode>()), "");
  EXPECT_NE(why(std::make_shared<PhVoicesNode>()), "");
  EXPECT_NE(why(std::make_shared<PhSpectralNode>()), "");
}

TEST(PhSpectralTest, ItsNodesSayWhenTheyAreElsewhere) {
  Patch patch;
  auto *split = patch.add<PhSpectrumSplitNode>();
  patch.wire(patch.in, "out", split, "in");
  patch.wire(split, "magnitude", patch.out, "in");
  const Sound after = patch.play(noise(1000));
  EXPECT_NEAR(rms(after, 0), 0.0, 1e-9);
  EXPECT_EQ(split->status().severity, PhSeverity::Error);
}

TEST(PhSpectralTest, GoesOnThroughAnEdit) {
  Within patch;
  auto *gain = patch.put<PhSignalGainNode>();
  patch.link(patch.inside, "in", gain, "in");
  patch.link(gain, "out", patch.outside, "out");
  const Sound before = noise(20000);
  Sound after;
  for (int part = 0; part < 4; ++part) {
    const Sound out = patch.play(Sound(before.begin() + part * 10000,
                                       before.begin() + (part + 1) * 10000));
    after.insert(after.end(), out.begin(), out.end());
    patch.put<PhSpectrumBinsNode>();
    patch.compile();
  }
  expectLater(before, after, 2048, 2e-5f);
}

TEST(PhSpectralTest, IsSavedWithWhatIsInIt) {
  PhGraphScene scene;
  auto *spectral = static_cast<PhSpectralNode *>(
      scene.graph().addNode(std::make_shared<PhSpectralNode>()));
  spectral->setSize(4096);
  spectral->addNode(std::make_shared<PhSpectrumFreezeNode>());
  const PhArchive saved = PhGraphArchive::saveGraph(scene.graph());
  PhGraphScene other;
  ASSERT_TRUE(PhGraphArchive::loadGraph(other.graph(), saved));
  PhSpectralNode *read = nullptr;
  for (PhGraphNode *node : other.graph().rootContainer().nodes())
    if (auto *found = dynamic_cast<PhSpectralNode *>(node))
      read = found;
  ASSERT_NE(read, nullptr);
  EXPECT_EQ(read->size(), 4096);
  EXPECT_NE(read->findInput("in"), nullptr);
  EXPECT_NE(read->findOutput("out"), nullptr);
  EXPECT_EQ(std::ranges::count_if(read->container().nodes(),
                                  [](PhGraphNode *node) {
                                    return dynamic_cast<PhSpectrumFreezeNode *>(
                                        node);
                                  }),
            1);
}

// ── Pitch and frequency ──────────────────────────────────────────────────────

TEST(PhPitchShiftTest, MovesATone) {
  for (const auto &[semitones, hertz] :
       {std::pair{7.0f, 330.0}, {-5.0f, 1000.0}, {12.0f, 220.0}}) {
    Patch patch;
    auto *shift = patch.add<PhSignalPitchShiftNode>();
    shift->setPitch(semitones);
    patch.wire(patch.in, "out", shift, "in");
    patch.wire(shift, "out", patch.out, "in");
    const Sound after = patch.play(sine(hertz, 0.4, 0.2, 60000));
    const double to = hertz * std::exp2(semitones / 12.0);
    EXPECT_NEAR(strength(after, to, 12000), 0.4, 0.03) << to;
    EXPECT_NEAR(strength(after, to, 12000, 1), 0.2, 0.015) << to;
    EXPECT_NEAR(strength(after, hertz, 12000), 0.0, 0.01);
    EXPECT_NEAR(rms(after, 12000), 0.4 / std::numbers::sqrt2, 0.03)
        << "and nothing beside it";
  }
}

TEST(PhPitchShiftTest, MovesAChordAndLeavesWhatIsNotMoved) {
  Patch patch;
  auto *shift = patch.add<PhSignalPitchShiftNode>();
  shift->setSize(4096);
  patch.wire(patch.in, "out", shift, "in");
  patch.wire(shift, "out", patch.out, "in");
  const Sound chord = sine(262.0, 0.2, 0.2, 60000) +
                      sine(330.0, 0.2, 0.2, 60000) +
                      sine(392.0, 0.2, 0.2, 60000);
  expectLater(chord, patch.play(chord), 4096, 0.002f);
  shift->setPitch(3.0f);
  const Sound after = patch.play(chord);
  const double ratio = std::exp2(3.0 / 12.0);
  for (const double hertz : {262.0, 330.0, 392.0})
    EXPECT_NEAR(strength(after, hertz * ratio, 12000), 0.2, 0.04) << hertz;
}

TEST(PhFrequencyShiftTest, MovesEveryFrequencyByAsMuch) {
  Patch patch;
  auto *shift = patch.add<PhSignalFrequencyShiftNode>();
  shift->setShift(100.0f);
  patch.wire(patch.in, "out", shift, "in");
  patch.wire(shift, "out", patch.out, "in");
  const Sound two =
      sine(440.0, 0.3, 0.3, 48000) + sine(3000.0, 0.2, 0.2, 48000);
  Sound after = patch.play(two);
  EXPECT_NEAR(strength(after, 540.0, 5000), 0.3, 0.003);
  EXPECT_NEAR(strength(after, 3100.0, 5000), 0.2, 0.003);
  EXPECT_NEAR(strength(after, 340.0, 5000), 0.0, 0.002)
      << "none of it goes the other way";
  EXPECT_NEAR(strength(after, 440.0, 5000), 0.0, 0.002);
  shift->setShift(-100.0f);
  after = patch.play(two);
  EXPECT_NEAR(strength(after, 340.0, 5000), 0.3, 0.003);
  EXPECT_NEAR(strength(after, 2900.0, 5000), 0.2, 0.003);
}

// ── Convolution ──────────────────────────────────────────────────────────────

TEST(PhConvolverTest, IsTheSumItStandsFor) {
  // Of a length that ends in the middle of a piece, and in blocks that do too.
  constexpr int kLength = 3333;
  constexpr int kFrames = 6000;
  std::mt19937 random(7);
  std::normal_distribution<float> level(0.0f, 0.1f);
  std::vector<float> recording(kLength * 2);
  std::ranges::generate(recording, [&] { return level(random); });
  std::vector<float> sound(kFrames);
  std::ranges::generate(sound, [&] { return level(random); });

  PhAudioConvolver convolver;
  convolver.prepare(PhAudioConvolver::make(recording, 2), 2);
  std::vector<float> after = sound;
  std::vector<float> right(kFrames);
  for (int at = 0, block = 1; at < kFrames;
       at += block, block = block * 3 % 701) {
    const int frames = std::min(block, kFrames - at);
    convolver.process(1, after.data() + at, right.data() + at, frames);
    convolver.process(0, after.data() + at, after.data() + at, frames);
    block = frames;
  }
  for (int f = 0; f < kFrames; f += 37)
    for (int c = 0; c < 2; ++c) {
      double sum = 0.0;
      for (int i = 0; i < kLength && i <= f; ++i)
        sum += static_cast<double>(recording[static_cast<size_t>(i * 2 + c)]) *
               sound[static_cast<size_t>(f - i)];
      ASSERT_NEAR((c == 0 ? after : right)[static_cast<size_t>(f)], sum, 1e-4)
          << f << " of " << c;
    }
}

TEST(PhConvolutionTest, PutsASoundInAPlace) {
  // Heard at once, and again half as loud two thousand frames later, on the
  // right alone.
  auto samples = std::make_shared<std::vector<float>>(2 * 3000, 0.0f);
  (*samples)[0] = (*samples)[1] = 1.0f;
  (*samples)[2000 * 2 + 1] = 0.5f;
  auto place = std::make_shared<PhAudioClipResource>();
  place->setClip(std::make_shared<PhAudioClip>(samples, 2, kRate));

  Patch patch;
  auto *room = patch.add<PhSignalConvolutionNode>();
  patch.wire(patch.in, "out", room, "in");
  patch.wire(room, "out", patch.out, "in");
  const Sound before = noise(8000);
  EXPECT_EQ(patch.play(before), before) << "no recording, no change";

  room->setImpulse(PhRef<PhAudioClipResource>(place));
  room->setMix(1.0f);
  room->setNormalize(false);
  patch.compile();
  patch.play(Sound(4000 * 2, 0.0f));
  const Sound after = patch.play(before);
  for (int f = 2000; f < 8000; f += 13) {
    const auto at = static_cast<size_t>(f * 2);
    ASSERT_NEAR(after[at], before[at], 1e-4);
    ASSERT_NEAR(after[at + 1], before[at + 1] + 0.5f * before[at + 1 - 4000],
                1e-4);
  }

  // As loud as any other: what is there twice is made fainter.
  room->setNormalize(true);
  patch.compile();
  patch.play(Sound(4000 * 2, 0.0f));
  const Sound even = patch.play(noise(40000));
  EXPECT_NEAR(rms(even, 4000, 1), rms(noise(40000), 4000, 1), 0.01);
}

// One that is no number does not stay.
TEST(PhSpectralTest, ANumberThatIsNoneIsSoonOver) {
  Patch patch;
  auto *shift = patch.add<PhSignalPitchShiftNode>();
  auto *moved = patch.add<PhSignalFrequencyShiftNode>();
  patch.wire(patch.in, "out", shift, "in");
  patch.wire(shift, "out", moved, "in");
  patch.wire(moved, "out", patch.out, "in");
  Sound broken = sine(500.0, 0.3, 0.3, 20000);
  broken[4000] = std::numeric_limits<float>::quiet_NaN();
  broken[4001] = std::numeric_limits<float>::infinity();
  patch.play(broken);
  const Sound after = patch.play(sine(500.0, 0.3, 0.3, 40000));
  EXPECT_NEAR(strength(after, 500.0, 8000), 0.3, 0.01);
}
