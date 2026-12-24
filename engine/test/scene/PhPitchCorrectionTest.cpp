// A voice put in tune: which note it is put on, how fast, what of it stays as
// it was, and the node that has the settings.

#include <audio/PhAudioPitch.hpp>
#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioTuner.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <graph/nodes/signal/PhSignalPitchCorrectionNode.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;
using Sound = std::vector<float>; // one channel

double hertzOf(double note) { return 440.0 * std::exp2((note - 69.0) / 12.0); }

// Something like a voice: its overtones are loudest about `throat`, whatever it
// sings. `note` by the second.
Sound sing(const std::function<double(double)> &note, int frames,
           double throat = 900.0, int rate = kRate) {
  Sound sound(static_cast<size_t>(frames));
  double phase = 0.0;
  for (int i = 0; i < frames; ++i) {
    const double hertz = hertzOf(note(static_cast<double>(i) / rate));
    phase += hertz / rate;
    double x = 0.0;
    for (int k = 1; k * hertz < 4000.0; ++k) {
      const double off = (k * hertz - throat) / 250.0;
      x += (0.15 / k + 0.25 * std::exp(-off * off)) *
           std::sin(2.0 * std::numbers::pi * k * phase);
    }
    sound[static_cast<size_t>(i)] = static_cast<float>(0.4 * x);
  }
  return sound;
}
Sound sing(double note, int frames) {
  return sing([note](double) { return note; }, frames);
}
Sound hiss(int frames) {
  std::mt19937 random(3);
  std::uniform_real_distribution<float> level(-0.3f, 0.3f);
  Sound sound(static_cast<size_t>(frames));
  std::ranges::generate(sound, [&] { return level(random); });
  return sound;
}

double noteAt(const Sound &sound, int frame, int rate = kRate) {
  PhAudioPitch pitch;
  const auto found =
      pitch.find(std::span(sound).subspan(static_cast<size_t>(frame), 2048),
                 rate, 70.0, 1500.0);
  EXPECT_GT(found.clarity, 0.8) << "at " << frame;
  return 69.0 + 12.0 * std::log2(found.frequency / 440.0);
}
double strength(const Sound &sound, double hertz, int from) {
  double re = 0.0, im = 0.0, weights = 0.0;
  const int frames = static_cast<int>(sound.size());
  for (int f = from; f < frames; ++f) {
    const double weight = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi *
                                               (f - from) / (frames - from));
    const double angle = 2.0 * std::numbers::pi * hertz * f / kRate;
    re += sound[static_cast<size_t>(f)] * weight * std::cos(angle);
    im += sound[static_cast<size_t>(f)] * weight * std::sin(angle);
    weights += weight;
  }
  return 2.0 * std::hypot(re, im) / weights;
}
double rms(const Sound &sound, int from, int to) {
  double sum = 0.0;
  for (int i = from; i < to; ++i)
    sum +=
        double(sound[static_cast<size_t>(i)]) * sound[static_cast<size_t>(i)];
  return std::sqrt(sum / (to - from));
}
float farthest(const Sound &before, const Sound &after, int late, int from,
               int to) {
  float most = 0.0f;
  for (int i = from; i < to; ++i)
    most = std::max(most, std::abs(after[static_cast<size_t>(i + late)] -
                                   before[static_cast<size_t>(i)]));
  return most;
}

struct Tuner {
  PhAudioTuner tuner;
  PhAudioTuner::Settings settings;

  explicit Tuner(double lowest = 80.0, int rate = kRate) {
    tuner.prepare(1, rate, lowest, 1000.0);
    settings.seconds = 0.0;
  }
  Sound play(Sound sound, int block = 500) {
    const int frames = static_cast<int>(sound.size());
    for (int at = 0; at < frames; at += block) {
      float *data = sound.data() + at;
      tuner.process(&data, &data, std::min(block, frames - at), settings);
    }
    return sound;
  }
};

constexpr uint16_t kCMajor = 0xab5; // C D E F G A B

} // namespace

TEST(PhAudioTunerTest, PutsAVoiceOnTheNearestNote) {
  for (const double note : {45.3, 57.4, 60.0, 64.7, 71.6, 80.35}) {
    Tuner rig;
    const Sound after = rig.play(sing(note, 48000));
    for (const int at : {16000, 24000, 40000})
      EXPECT_NEAR(noteAt(after, at), std::round(note), 0.04) << note;
  }
}

TEST(PhAudioTunerTest, OnlyOnTheNotesOfTheScale) {
  Tuner rig;
  rig.settings.keys = kCMajor;
  EXPECT_NEAR(noteAt(rig.play(sing(61.2, 40000)), 30000), 62.0, 0.04)
      << "C sharp is not in it, and D is nearer than C";
  rig.tuner.reset();
  rig.settings.held.set(55);
  rig.settings.held.set(64);
  EXPECT_NEAR(noteAt(rig.play(sing(61.2, 40000)), 30000), 64.0, 0.05)
      << "while there are notes held it is one of them";
  rig.tuner.reset();
  rig.settings.held.reset();
  rig.settings.keys = 0;
  EXPECT_NEAR(noteAt(rig.play(sing(61.2, 40000)), 30000), 61.2, 0.03)
      << "with none to go to it stays";
}

TEST(PhAudioTunerTest, FollowsWhatTheOthersAreTunedTo) {
  Tuner rig;
  rig.settings.concert = 432.0;
  EXPECT_NEAR(noteAt(rig.play(sing(69.0, 40000)), 30000),
              69.0 + 12.0 * std::log2(432.0 / 440.0), 0.03);
}

TEST(PhAudioTunerTest, GoesAsFarAndAsFastAsItIsTold) {
  Tuner half;
  half.settings.amount = 0.5f;
  EXPECT_NEAR(noteAt(half.play(sing(60.4, 40000)), 30000), 60.2, 0.04);

  Tuner slow;
  slow.settings.seconds = 0.3;
  const Sound after = slow.play(sing(60.4, 96000));
  const int late = slow.tuner.latency();
  EXPECT_NEAR(noteAt(after, late + 2400), 60.35, 0.06) << "hardly begun";
  EXPECT_NEAR(noteAt(after, late + 14400), 60.0 + 0.4 * std::exp(-1.0), 0.06);
  EXPECT_NEAR(noteAt(after, 90000), 60.0, 0.03);
}

// A vibrato is flat when it is put right at once, and one when there is time.
TEST(PhAudioTunerTest, LeavesAVibratoWhenItIsSlow) {
  const auto vibrato = [](double t) {
    return 60.2 + 0.3 * std::sin(2.0 * std::numbers::pi * 5.5 * t);
  };
  const auto width = [&](double seconds) {
    Tuner rig;
    rig.settings.seconds = seconds;
    const Sound after = rig.play(sing(vibrato, 96000));
    double least = 200.0, most = 0.0;
    for (int at = 48000; at < 93000; at += 480) {
      const double note = noteAt(after, at);
      least = std::min(least, note);
      most = std::max(most, note);
    }
    return most - least;
  };
  EXPECT_LT(width(0.0), 0.12);
  EXPECT_GT(width(0.5), 0.45);
}

// The throat stays: what is loudest in it is where it was, though all of its
// overtones have moved.
TEST(PhAudioTunerTest, IsTheSameVoice) {
  Tuner rig;
  rig.settings.held.set(57);
  const Sound before = sing(52.0, 72000);
  const Sound after = rig.play(before);
  EXPECT_NEAR(noteAt(after, 40000), 57.0, 0.05);
  const auto loudest = [](const Sound &sound, double hertz) {
    double most = 0.0, at = 0.0;
    for (int k = 2; k * hertz < 3000.0; ++k)
      if (const double here = strength(sound, k * hertz, 24000); here > most) {
        most = here;
        at = k * hertz;
      }
    return at;
  };
  EXPECT_NEAR(loudest(before, hertzOf(52.0)), 900.0, 100.0);
  EXPECT_NEAR(loudest(after, hertzOf(57.0)), 900.0, 130.0);
  EXPECT_NEAR(rms(after, 24000, 72000) / rms(before, 24000, 72000), 1.0, 0.25);
}

TEST(PhAudioTunerTest, WhatHasNoNoteIsUntouched) {
  Tuner rig;
  const int late = rig.tuner.latency();
  EXPECT_EQ(late, PhAudioTuner::latencyFor(kRate, 80.0));
  const Sound before = hiss(48000);
  EXPECT_LT(farthest(before, rig.play(before), late, 0, 48000 - late), 1e-5f);

  Tuner off;
  off.settings.amount = 0.0f;
  const Sound voice = sing(60.4, 48000);
  EXPECT_LT(farthest(voice, off.play(voice), late, 0, 48000 - late), 1e-5f)
      << "nor is a voice, where nothing is to be corrected";
}

// Breath after a note is heard when it was breathed.
TEST(PhAudioTunerTest, IsOnTimeAfterANote) {
  Tuner rig;
  rig.settings.held.set(63);
  Sound before = sing(60.0, 24000);
  const Sound breath = hiss(24000);
  before.insert(before.end(), breath.begin(), breath.end());
  const Sound after = rig.play(before);
  const int late = rig.tuner.latency();
  EXPECT_LT(farthest(before, after, late, 28000, 48000 - late), 1e-5f);
  // And nowhere is it louder than both, or a hole.
  for (int at = late + 2000; at + 960 < 48000; at += 480) {
    EXPECT_GT(rms(after, at, at + 960), 0.03) << at;
    EXPECT_LT(rms(after, at, at + 960), 0.35) << at;
  }
}

TEST(PhAudioTunerTest, BlocksAndRatesMakeNoDifference) {
  const Sound voice = sing(60.4, 30000);
  Tuner one, two;
  EXPECT_LT(farthest(one.play(voice, 500), two.play(voice, 37), 0, 0, 30000),
            1e-6f);
  for (const int rate : {16000, 44100, 96000, 192000}) {
    Tuner rig(80.0, rate);
    const Sound after =
        rig.play(sing([](double) { return 60.4; }, rate, 900.0, rate));
    // As long a stretch as at the usual rate.
    PhAudioPitch pitch;
    const auto found =
        pitch.find(std::span(after).subspan(static_cast<size_t>(rate / 2),
                                            static_cast<size_t>(rate / 24)),
                   rate, 70.0, 1000.0);
    EXPECT_NEAR(69.0 + 12.0 * std::log2(found.frequency / 440.0), 60.0, 0.04)
        << rate;
  }
}

// Every setting at its ends, with what is no number in between.
TEST(PhAudioTunerTest, NothingItIsGivenBreaksIt) {
  for (const double lowest : {40.0, 80.0, 400.0, 1000.0}) {
    Tuner rig(lowest);
    std::mt19937 random(7);
    for (int round = 0; round < 60; ++round) {
      rig.settings.amount = static_cast<float>(random() % 3) * 0.5f;
      rig.settings.seconds = static_cast<double>(random() % 3) * 0.05;
      rig.settings.held.reset();
      if (random() % 2)
        rig.settings.held.set(random() % 128);
      Sound sound =
          random() % 4 == 0 ? hiss(3000) : sing(35.0 + random() % 60, 3000);
      if (random() % 8 == 0)
        sound[100] = std::numeric_limits<float>::quiet_NaN();
      const Sound after = rig.play(sound, 1 + static_cast<int>(random() % 900));
      for (const float x : after)
        ASSERT_TRUE(std::isfinite(x) && std::abs(x) < 4.0f) << x;
    }
    rig.settings = {};
    rig.play(Sound(20000, 0.0f));
    EXPECT_EQ(rms(rig.play(Sound(20000, 0.0f)), 0, 20000), 0.0);
  }
}

namespace {

// Hands on what is put in `now`, once.
class Keys : public PhSignalGraphNode {
public:
  std::shared_ptr<std::vector<PhAudioEvent>> now =
      std::make_shared<std::vector<PhAudioEvent>>();

  Keys() { addEventOutput("notes"); }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      std::shared_ptr<std::vector<PhAudioEvent>> now;
      void process(const PhAudioProcessBlock &block) override {
        for (const PhAudioEvent &event : *now)
          block.eventsOut()->add(event);
        now->clear();
      }
    };
    auto processor = std::make_unique<Processor>();
    processor->now = now;
    return processor;
  }
  void add(PhAudioEventType type, int number, uint32_t note) {
    PhAudioEvent event;
    event.type = type;
    event.number = static_cast<int16_t>(number);
    event.note = note;
    event.value = 0.5f;
    now->push_back(event);
  }
};

struct Patch {
  PhGraphContainer container;
  std::unique_ptr<PhAudioChain> chain;
  PhSignalMixInputNode *in = add<PhSignalMixInputNode>();
  PhSignalPitchCorrectionNode *tune = add<PhSignalPitchCorrectionNode>();
  PhSignalOutputNode *out = add<PhSignalOutputNode>();

  Patch() {
    container.connect(in->findOutput("out"), tune->findInput("in"));
    container.connect(tune->findOutput("out"), out->findInput("in"));
    tune->setTime(0.0f);
    compile();
  }
  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    container.addNode(std::move(node));
    return raw;
  }
  void compile() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    ASSERT_NE(build.chain, nullptr) << build.error;
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  // Half as loud on the right.
  void play(const Sound &sound, Sound &left, Sound &right) {
    std::vector<float> both;
    for (const float x : sound) {
      both.push_back(x);
      both.push_back(x * 0.5f);
    }
    for (size_t at = 0; at < sound.size(); at += 500)
      chain->processInterleaved(
          both.data() + at * 2, 2,
          static_cast<int>(std::min<size_t>(500, sound.size() - at)));
    left.clear();
    right.clear();
    for (size_t i = 0; i < both.size(); i += 2) {
      left.push_back(both[i]);
      right.push_back(both[i + 1]);
    }
  }
};

} // namespace

TEST(PhPitchCorrectionNodeTest, PutsBothSidesOnTheScaleAtOnce) {
  Patch patch;
  patch.tune->setScale(PhMusicalScale::Major);
  patch.tune->setRoot(2); // D: C sharp is in it, and C is not
  Sound left, right;
  patch.play(sing(60.3, 40000), left, right);
  EXPECT_NEAR(noteAt(left, 30000), 61.0, 0.04);
  float most = 0.0f;
  for (size_t i = 0; i < left.size(); ++i)
    most = std::max(most, std::abs(left[i] * 0.5f - right[i]));
  EXPECT_LT(most, 1e-5f);

  // An edit that leaves it as it is, is not heard.
  patch.add<PhSignalMixInputNode>();
  patch.compile();
  patch.play(sing(60.3, 4000), left, right);
  EXPECT_GT(rms(left, 0, 1500), 0.05);
}

TEST(PhPitchCorrectionNodeTest, GoesToTheNotesThatAreHeld) {
  using Type = PhAudioEventType;
  Patch patch;
  auto *keys = patch.add<Keys>();
  ASSERT_NE(patch.container.connect(keys->findOutput("notes"),
                                    patch.tune->findInput("notes")),
            nullptr);
  patch.compile();
  const Sound voice = sing(60.3, 24000);
  Sound left, right;
  const auto sung = [&] {
    patch.play(voice, left, right);
    return noteAt(left, 20000);
  };
  EXPECT_NEAR(sung(), 60.0, 0.05);
  // The same key twice, and let go of once: it is held still.
  keys->add(Type::NoteOn, 64, 1);
  keys->add(Type::NoteOn, 64, 2);
  EXPECT_NEAR(sung(), 64.0, 0.05);
  keys->add(Type::NoteOff, 64, 1);
  EXPECT_NEAR(sung(), 64.0, 0.05);
  patch.tune->setLowest(100.0f); // made anew, with the keys as they are
  patch.compile();
  EXPECT_NEAR(sung(), 64.0, 0.05);
  keys->add(Type::NoteOff, 64, 2);
  EXPECT_NEAR(sung(), 60.0, 0.05);
  keys->add(Type::NoteOn, 57, 3);
  EXPECT_NEAR(sung(), 57.0, 0.05);
  keys->add(Type::Silence, 0, 0);
  EXPECT_NEAR(sung(), 60.0, 0.05);
}

TEST(PhPitchCorrectionNodeTest, KnowsTheScales) {
  EXPECT_EQ(phMusicalScaleKeys(PhMusicalScale::Chromatic), 0xfff);
  EXPECT_EQ(phMusicalScaleKeys(PhMusicalScale::Major), kCMajor);
}

TEST(PhPitchCorrectionNodeTest, SaysHowLateItIsAndKeepsItsSettings) {
  PhSignalPitchCorrectionNode node;
  PhAudioProcessSetup setup;
  setup.sampleRate = kRate;
  EXPECT_EQ(node.latency(setup), PhAudioTuner::latencyFor(kRate, 80.0));
  EXPECT_NEAR(node.latency(setup) / 48.0, 50.0, 2.0) << "in ms";
  const uint64_t before = node.processorSignature();
  node.setLowest(160.0f);
  EXPECT_NE(node.processorSignature(), before);
  EXPECT_NEAR(node.latency(setup) / 48.0, 25.0, 2.0);
  node.setCompensate(false);
  EXPECT_EQ(node.latency(setup), 0);
  node.setLowest(std::numeric_limits<float>::quiet_NaN());
  EXPECT_EQ(node.lowest(), 160.0f);
  node.setAmount(3.0f);
  EXPECT_EQ(node.amount(), 1.0f);
}
