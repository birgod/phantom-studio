// How loud a sound is in each band of frequencies, and the node that gives it
// to a graph, from either kind of sound there is in one.

#include <audio/PhAudioBuffer.hpp>
#include <audio/PhAudioSpectrum.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/audio/PhAudioSpectrumNode.hpp>
#include <graph/nodes/channels/PhSelectChannelsNode.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Sound = std::vector<float>;
using Numbers = std::vector<double>;

// Interleaved; `right` is how much of it is in the second of two channels.
Sound sine(double hertz, double level, int frames, int rate, int channels = 1,
           double right = 1.0, int from = 0) {
  Sound sound;
  for (int f = 0; f < frames; ++f) {
    const double x =
        level * std::sin(2.0 * std::numbers::pi * hertz * (from + f) / rate);
    for (int c = 0; c < channels; ++c)
      sound.push_back(static_cast<float>(c == 1 ? x * right : x));
  }
  return sound;
}

PhVariant block(Sound samples, int channels, int rate) {
  return PhVariant(
      std::make_shared<PhAudioBuffer>(std::move(samples), channels, rate));
}

size_t loudest(const Numbers &levels) {
  return static_cast<size_t>(std::ranges::max_element(levels) - levels.begin());
}

Numbers bandsOf(const PhAudioSpectrumNode &node) {
  const auto bands = node.findOutput("bands")->value().getAs<PhChannels>();
  return bands ? bands->values() : Numbers{};
}

} // namespace

TEST(PhAudioSpectrumTest, ASineIsAsHighInItsBandAsItIs) {
  PhAudioSpectrum spectrum;
  const Numbers edges = PhAudioSpectrum::edges(6, 100.0, 6400.0);
  ASSERT_EQ(edges.size(), 7u);
  EXPECT_NEAR(edges[1], 200.0, 1e-9) << "an octave each";
  EXPECT_NEAR(edges[6], 6400.0, 1e-9);
  for (const int rate : {22050, 48000, 96000})
    for (const int frames : {rate / 20, rate / 8}) {
      const Numbers levels =
          spectrum.measure(sine(1130.0, 0.5, frames, rate), 1, rate, edges);
      ASSERT_EQ(levels.size(), 6u);
      for (size_t i = 0; i < levels.size(); ++i)
        EXPECT_NEAR(levels[i], i == 3 ? 0.5 : 0.0, 0.004)
            << i << " of " << frames << " at " << rate;
    }
}

TEST(PhAudioSpectrumTest, ChannelsAreTakenTogetherAndNeverCancel) {
  PhAudioSpectrum spectrum;
  const Numbers edges{500.0, 2000.0};
  constexpr int kRate = 48000;
  const auto level = [&](int channels, double right) {
    return spectrum.measure(sine(1000.0, 0.5, 4096, kRate, channels, right),
                            channels, kRate, edges)[0];
  };
  EXPECT_NEAR(level(1, 1.0), 0.5, 0.002);
  EXPECT_NEAR(level(2, 1.0), 0.5, 0.002);
  EXPECT_NEAR(level(2, -1.0), 0.5, 0.002) << "one the other upside down";
  EXPECT_NEAR(level(2, 0.0), 0.5 / std::sqrt(2.0), 0.002);
  EXPECT_NEAR(level(3, 1.0), 0.5, 0.002);
}

TEST(PhAudioSpectrumTest, WhatItCannotMeasureIsQuiet) {
  PhAudioSpectrum spectrum;
  const Numbers edges{100.0, 1000.0, 30000.0, 40000.0};
  EXPECT_EQ(spectrum.measure({}, 2, 48000, edges), (Numbers{0, 0, 0}));
  EXPECT_EQ(spectrum.measure(sine(500, 1, 100, 48000), 0, 48000, edges),
            (Numbers{0, 0, 0}));
  Sound sound = sine(500.0, 0.5, 4096, 48000);
  EXPECT_NEAR(spectrum.measure(sound, 1, 48000, edges)[2], 0.0, 1e-9)
      << "above half the sample rate";
  sound[10] = std::numeric_limits<float>::quiet_NaN();
  sound[20] = std::numeric_limits<float>::infinity();
  const Numbers levels = spectrum.measure(sound, 1, 48000, edges);
  EXPECT_NEAR(levels[0], 0.5, 0.01) << "what is no number is left out";
  EXPECT_TRUE(std::ranges::all_of(
      levels, [](double level) { return std::isfinite(level); }));
}

TEST(PhAudioSpectrumNodeTest, HearsTheBlocksOfAMicrophone) {
  PhGraphScene scene;
  auto *node = static_cast<PhAudioSpectrumNode *>(
      scene.graph().addNode(std::make_shared<PhAudioSpectrumNode>()));
  node->setScale(PhSpectrumScale::Amplitude);
  node->setBands(6);
  node->setLowest(100.0);
  node->setHighest(6400.0);
  EXPECT_FALSE(node->isListener()) << "it needs no output for that";
  scene.start();
  scene.update(0.01);
  EXPECT_EQ(bandsOf(*node), Numbers(6, 0.0)) << "there from the start";

  // In blocks of any length, shorter than what it looks at.
  int at = 0;
  for (const int frames : {500, 1333, 7, 2048, 960, 960}) {
    node->findInput("audio")->setValue(
        block(sine(300.0, 0.25, frames, 48000, 2, 1.0, at), 2, 48000));
    at += frames;
    scene.update(0.02);
  }
  EXPECT_NEAR(bandsOf(*node)[1], 0.25, 0.003);
  EXPECT_EQ(loudest(bandsOf(*node)), 1u);

  // At another rate and width it is another sound.
  node->findInput("audio")->setValue(
      block(sine(3000.0, 0.25, 4410, 44100), 1, 44100));
  scene.update(0.02);
  EXPECT_NEAR(bandsOf(*node)[4], 0.25, 0.003);
  EXPECT_NEAR(bandsOf(*node)[1], 0.0, 0.003);

  // For a frame without a block it stays, but not once it was stopped.
  node->findInput("audio")->setValue(PhVariant());
  scene.update(0.02);
  EXPECT_NEAR(bandsOf(*node)[4], 0.25, 0.003);
  node->setBands(3);
  scene.update(0.02);
  EXPECT_NEAR(bandsOf(*node)[2], 0.25, 0.003) << "another look at the same";
  for (int i = 0; i < 20; ++i)
    scene.update(0.02);
  EXPECT_EQ(bandsOf(*node), Numbers(3, 0.0));
  scene.stop();
}

TEST(PhAudioSpectrumNodeTest, GivesLoudnessFromNothingToOne) {
  PhGraphScene scene;
  auto *node = static_cast<PhAudioSpectrumNode *>(
      scene.graph().addNode(std::make_shared<PhAudioSpectrumNode>()));
  node->setBands(1);
  node->setLowest(200.0);
  node->setHighest(5000.0);
  scene.start();
  const auto levelOf = [&](double level) {
    node->findInput("audio")->setValue(
        block(sine(1000.0, level, 24000, 48000), 1, 48000));
    scene.update(0.02);
    return bandsOf(*node).at(0);
  };
  EXPECT_NEAR(levelOf(1.0), 1.0, 0.001);
  EXPECT_NEAR(levelOf(0.1), 2.0 / 3.0, 0.001) << "20 of 60 dB down";
  EXPECT_NEAR(levelOf(0.0005), 0.0, 1e-9);
  EXPECT_NEAR(levelOf(0.0), 0.0, 1e-9);
  node->setFloorLevel(-40.0);
  EXPECT_NEAR(levelOf(0.1), 0.5, 0.001);
  scene.stop();
}

TEST(PhAudioSpectrumNodeTest, NamesItsBandsAfterTheirFrequency) {
  PhGraphScene scene;
  auto *node = static_cast<PhAudioSpectrumNode *>(
      scene.graph().addNode(std::make_shared<PhAudioSpectrumNode>()));
  auto *bass = static_cast<PhSelectChannelsNode *>(
      scene.graph().addNode(std::make_shared<PhSelectChannelsNode>()));
  bass->setChannels("[20-250]Hz");
  ASSERT_NE(scene.graph().connectByPortNames(node, "bands", bass, "in"),
            nullptr);
  node->setBands(5);
  node->setLowest(100.0);
  node->setHighest(3200.0);
  scene.start();
  scene.update(0.02);
  const auto bands = node->findOutput("bands")->value().getAs<PhChannels>();
  ASSERT_NE(bands, nullptr);
  EXPECT_EQ(*bands->names(),
            (PhChannels::Names{"141Hz", "283Hz", "566Hz", "1131Hz", "2263Hz"}));
  const auto low = bass->findOutput("out")->value().getAs<PhChannels>();
  ASSERT_NE(low, nullptr);
  EXPECT_EQ(*low->names(), (PhChannels::Names{"141Hz"}));

  // Closer together than a hertz, and the wrong way round.
  node->setBands(3);
  node->setLowest(20.0);
  node->setHighest(19.0);
  scene.update(0.02);
  const auto near = node->findOutput("bands")->value().getAs<PhChannels>();
  ASSERT_NE(near, nullptr);
  EXPECT_EQ(near->names()->size(), 3u);
  EXPECT_NE((*near->names())[1], (*near->names())[2]);
  scene.stop();
}

TEST(PhAudioSpectrumNodeTest, ListensToASignalAndLeavesItAsItIs) {
  constexpr int kRate = 48000;
  PhGraphScene scene;
  PhGraphContainer &container = scene.graph().rootContainer();
  auto in = std::make_shared<PhSignalMixInputNode>();
  auto node = std::make_shared<PhAudioSpectrumNode>();
  node->setScale(PhSpectrumScale::Amplitude);
  node->setBands(6);
  node->setLowest(100.0);
  node->setHighest(6400.0);
  scene.graph().addNode(in);
  scene.graph().addNode(node);
  EXPECT_TRUE(phSignalBuses(container).empty()) << "nothing to hear yet";
  ASSERT_NE(container.connect(in->findOutput("out"), node->findInput("signal")),
            nullptr);
  EXPECT_EQ(phSignalBuses(container), std::vector<std::string>{""});

  PhAudioProcessSetup setup;
  setup.sampleRate = kRate;
  PhSignalChainBuild build = phBuildSignalChain(container, setup);
  ASSERT_TRUE(build.error.empty()) << build.error;
  int at = 0;
  const auto play = [&](double hertz, int frames) {
    Sound sound = sine(hertz, 0.5, frames, kRate, 2, 1.0, at);
    const Sound before = sound;
    build.chain->processInterleaved(sound.data(), 2, frames);
    EXPECT_EQ(sound, before);
    at += frames;
    node->process();
  };
  // Far more than it keeps, so that it goes round.
  for (int i = 0; i < 40; ++i)
    play(1130.0, 5000);
  EXPECT_NEAR(bandsOf(*node)[3], 0.5, 0.003);
  EXPECT_EQ(loudest(bandsOf(*node)), 3u);
  play(150.0, 5000);
  EXPECT_NEAR(bandsOf(*node)[0], 0.5, 0.01);
  EXPECT_NEAR(bandsOf(*node)[3], 0.0, 0.01) << "only the last of it";

  // Another chain goes on with it.
  PhSignalChainBuild next = phBuildSignalChain(container, setup);
  next.chain->takeOver(*build.chain);
  build = std::move(next);
  play(150.0, 128);
  EXPECT_NEAR(bandsOf(*node)[0], 0.5, 0.02);
}
