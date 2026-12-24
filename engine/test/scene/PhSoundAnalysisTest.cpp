// What a sound is: how loud a programme is, which note, where one begins, and
// where the beat is.

#include <audio/PhAudioBuffer.hpp>
#include <audio/PhAudioOnsets.hpp>
#include <audio/PhAudioPitch.hpp>
#include <audio/PhBeatTracker.hpp>
#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioLoudness.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/audio/PhAudioOnsetNode.hpp>
#include <graph/nodes/audio/PhAudioPitchNode.hpp>
#include <graph/nodes/audio/PhBeatTrackerNode.hpp>
#include <graph/nodes/signal/PhSignalLoudnessNode.hpp>
#include <graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

double gainOf(double decibels) { return std::pow(10.0, decibels / 20.0); }

// A sine in as many channels, each as loud as it says, measured as it goes on.
struct Programme {
  PhAudioLoudness loudness;
  int rate;
  size_t channels;
  int64_t at = 0;

  Programme(int sampleRate, size_t count) : rate(sampleRate), channels(count) {
    loudness.prepare(rate, static_cast<int>(channels));
  }
  void play(double hertz, const std::vector<double> &decibels, double seconds) {
    std::vector<std::vector<float>> planes(channels, std::vector<float>(480));
    std::vector<const float *> input;
    for (const auto &plane : planes)
      input.push_back(plane.data());
    for (int64_t left = std::llround(seconds * rate); left > 0; left -= 480) {
      const int frames = static_cast<int>(std::min<int64_t>(left, 480));
      for (int f = 0; f < frames; ++f, ++at) {
        const double x = std::sin(2.0 * std::numbers::pi * hertz *
                                  static_cast<double>(at) / rate);
        for (size_t c = 0; c < channels; ++c)
          planes[c][static_cast<size_t>(f)] =
              static_cast<float>(x * gainOf(decibels[c]));
      }
      loudness.process(input.data(), static_cast<int>(channels), frames);
    }
  }
};

std::vector<float> tone(double hertz, int frames, int rate,
                        std::vector<double> overtones = {1.0}) {
  std::vector<float> sound;
  for (int f = 0; f < frames; ++f) {
    double x = 0.0;
    for (size_t i = 0; i < overtones.size(); ++i)
      x += overtones[i] * std::sin(2.0 * std::numbers::pi * hertz *
                                   static_cast<double>(i + 1) * f / rate);
    sound.push_back(static_cast<float>(x));
  }
  return sound;
}

} // namespace

// The first cases of EBU Tech 3341.
TEST(PhAudioLoudnessTest, AToneIsAsLoudAsTheStandardSays) {
  for (const int rate : {44100, 48000, 96000}) {
    Programme two(rate, 2);
    two.play(1000.0, {-23.0, -23.0}, 20.0);
    EXPECT_NEAR(two.loudness.reading().momentary, -23.0, 0.1) << rate;
    EXPECT_NEAR(two.loudness.reading().shortTerm, -23.0, 0.1) << rate;
    EXPECT_NEAR(two.loudness.reading().integrated, -23.0, 0.1) << rate;
    EXPECT_NEAR(two.loudness.reading().truePeak, -23.0, 0.1) << rate;
    EXPECT_NEAR(two.loudness.reading().range, 0.0, 0.11) << rate;
  }
  Programme one(48000, 1);
  one.play(997.0, {0.0}, 4.0);
  EXPECT_NEAR(one.loudness.reading().momentary, -3.01, 0.1);
}

TEST(PhAudioLoudnessTest, PausesAreNoPartOfTheWhole) {
  Programme programme(48000, 2);
  programme.play(1000.0, {-72.0, -72.0}, 10.0);
  programme.play(1000.0, {-36.0, -36.0}, 10.0);
  programme.play(1000.0, {-23.0, -23.0}, 60.0);
  programme.play(1000.0, {-36.0, -36.0}, 10.0);
  programme.play(1000.0, {-72.0, -72.0}, 10.0);
  EXPECT_NEAR(programme.loudness.reading().integrated, -23.0, 0.1);
  programme.loudness.reset();
  EXPECT_EQ(programme.loudness.reading().integrated, PhAudioLoudness::kSilence);
}

// Tech 3341's fifth case, and the first of Tech 3342.
TEST(PhAudioLoudnessTest, FiveChannelsAndTheRange) {
  Programme five(48000, 6);
  five.play(1000.0, {-28.0, -28.0, -24.0, 0.0, -30.0, -30.0}, 20.0);
  EXPECT_NEAR(five.loudness.reading().integrated, -23.0, 0.1)
      << "and the low one does not count";
  Programme range(48000, 2);
  range.play(1000.0, {-20.0, -20.0}, 20.0);
  range.play(1000.0, {-30.0, -30.0}, 20.0);
  EXPECT_NEAR(range.loudness.reading().range, 10.0, 1.0);
}

// A quarter of the rate, an eighth of a round off: no sample is at its top.
TEST(PhAudioLoudnessTest, SeesThePeaksBetweenTheSamples) {
  PhAudioLoudness loudness;
  loudness.prepare(48000, 1);
  std::vector<float> sound(9600);
  for (size_t f = 0; f < sound.size(); ++f)
    sound[f] = static_cast<float>(
        0.5 * std::sin(std::numbers::pi / 2.0 * static_cast<double>(f) +
                       std::numbers::pi / 4.0));
  // It does not begin at once, which would be a peak of its own.
  for (size_t f = 0; f < 480; ++f)
    sound[f] *= static_cast<float>(f) / 480.0f;
  const float *input = sound.data();
  loudness.process(&input, 1, static_cast<int>(sound.size()));
  EXPECT_NEAR(loudness.reading().truePeak, 20.0 * std::log10(0.5), 0.2);
}

TEST(PhAudioPitchTest, FindsTheNoteAndNotItsOvertones) {
  PhAudioPitch pitch;
  for (const int rate : {44100, 48000})
    for (const double hertz : {65.4, 110.0, 261.63, 440.0, 987.77}) {
      // The third is louder than the note itself.
      const auto sound = tone(hertz, 4000, rate, {0.2, 0.1, 0.3, 0.1});
      const auto found = pitch.find(sound, rate, 60.0, 1500.0);
      EXPECT_NEAR(1200.0 * std::log2(found.frequency / hertz), 0.0, 3.0)
          << hertz << " in cents";
      EXPECT_GT(found.clarity, 0.95);
    }
}

TEST(PhAudioPitchTest, NoiseIsNoNote) {
  PhAudioPitch pitch;
  std::mt19937 random(3);
  std::normal_distribution<float> level(0.0f, 0.2f);
  std::vector<float> noise(4000);
  std::ranges::generate(noise, [&] { return level(random); });
  EXPECT_LT(pitch.find(noise, 48000, 60.0, 1500.0).clarity, 0.5);
  EXPECT_EQ(pitch.find(std::vector<float>(4000), 48000, 60.0, 1500.0).clarity,
            0.0);
  EXPECT_EQ(pitch.find(std::vector<float>(3), 48000, 60.0, 1500.0).frequency,
            0.0);
}

namespace {

// Hits of a drum, a note over noise and then nothing, at the times given.
std::vector<float> hits(const std::vector<double> &times, double seconds,
                        double floor, int rate = 48000) {
  std::mt19937 random(5);
  std::normal_distribution<double> level(0.0, 1.0);
  std::vector<float> sound(static_cast<size_t>(seconds * rate));
  for (size_t f = 0; f < sound.size(); ++f) {
    double x = level(random) * floor;
    for (const double time : times) {
      const double since = static_cast<double>(f) / rate - time;
      if (since >= 0.0 && since < 0.3)
        x += std::exp(-since * 25.0) *
             (0.4 * std::sin(2.0 * std::numbers::pi * 180.0 * since) +
              0.1 * level(random));
    }
    sound[f] = static_cast<float>(x);
  }
  return sound;
}

} // namespace

TEST(PhAudioOnsetsTest, HearsEachHitOnce) {
  const std::vector<double> times = {0.5, 0.75, 1.0, 1.1, 1.8, 2.5};
  for (const double floor : {0.0, 0.002}) {
    const std::vector<float> sound = hits(times, 3.0, floor);
    PhAudioOnsets onsets;
    std::vector<double> found;
    // In pieces as long as a frame of a picture is.
    for (size_t at = 0; at < sound.size(); at += 800)
      onsets.listen(std::span(sound).subspan(
                        at, std::min<size_t>(800, sound.size() - at)),
                    48000, [&](double strength) {
                      EXPECT_GT(strength, 0.0);
                      found.push_back(static_cast<double>(at) / 48000);
                    });
    ASSERT_EQ(found.size(), times.size()) << "over " << floor;
    for (size_t i = 0; i < times.size(); ++i)
      EXPECT_NEAR(found[i], times[i], 0.03);
  }
}

TEST(PhAudioOnsetsTest, WhatGoesOnIsNoBeginning) {
  PhAudioOnsets onsets;
  int count = 0;
  onsets.listen(tone(300.0, 96000, 48000, {0.3, 0.2}), 48000,
                [&](double) { ++count; });
  EXPECT_LE(count, 1) << "its own beginning";
  count = 0;
  onsets.listen(hits({}, 3.0, 0.1), 48000, [&](double) { ++count; });
  EXPECT_LE(count, 1) << "nor is noise";
}

namespace {

// A drum on every beat, with a fainter one half way to the next.
struct Song {
  std::vector<double> beats;
  std::vector<float> sound;

  explicit Song(int sampleRate = 48000) : rate(sampleRate) {}
  // On from where it has come to, or silence for so many beats.
  void play(double tempo, int count, bool silent = false) {
    for (int i = 0; i < count; ++i, at += 60.0 / tempo) {
      sound.resize(static_cast<size_t>((at + 60.0 / tempo) * rate) + 1);
      if (silent)
        continue;
      beats.push_back(at);
      hit(at, 0.5);
      hit(at + 30.0 / tempo, 0.05);
    }
  }

private:
  int rate;
  double at = 0.4;
  std::mt19937 random{5};

  void hit(double time, double loud) {
    std::normal_distribution<double> level(0.0, 1.0);
    for (auto f = static_cast<size_t>(time * rate);
         f < std::min(sound.size(), static_cast<size_t>((time + 0.2) * rate));
         ++f) {
      const double since = static_cast<double>(f) / rate - time;
      sound[f] +=
          static_cast<float>(loud * std::exp(-since * 25.0) *
                             (std::sin(2.0 * std::numbers::pi * 80.0 * since) +
                              0.3 * level(random)));
    }
  }
};

// A picture's frame at a time. `told` is given the moment of each beat.
void track(PhBeatTracker &tracker, std::span<const float> sound, int rate,
           const std::function<void(double)> &told) {
  double last = std::floor(tracker.beatAt(tracker.seconds()));
  const auto frame = static_cast<size_t>(rate / 60);
  for (size_t at = 0; at < sound.size(); at += frame) {
    tracker.listen(sound.subspan(at, std::min(frame, sound.size() - at)), rate);
    const double beat = tracker.beatAt(tracker.seconds());
    if (tracker.found() && std::floor(beat) > last) {
      last = std::floor(beat);
      told(tracker.seconds() - (beat - last) * 60.0 / tracker.tempo());
    }
  }
}

// It goes on past the last one, which nothing is there to compare with.
bool isOver(const Song &song, double moment) {
  return moment > song.beats.back() + 0.1;
}

double fromNearest(const std::vector<double> &beats, double moment) {
  double least = 1e9;
  for (const double beat : beats)
    if (std::abs(moment - beat) < std::abs(least))
      least = moment - beat;
  return least;
}

} // namespace

TEST(PhBeatTrackerTest, FindsTheTempoAndTheBeat) {
  for (const auto &[rate, tempo] :
       {std::pair(16000, 127.3), std::pair(44100, 84.0),
        std::pair(48000, 127.3), std::pair(96000, 84.0)}) {
    Song song(rate);
    song.play(tempo, tempo < 100.0 ? 22 : 32);
    PhBeatTracker tracker;
    int count = 0;
    track(tracker, song.sound, rate, [&](double moment) {
      if (moment < 8.0 || isOver(song, moment))
        return;
      ++count;
      EXPECT_NEAR(fromNearest(song.beats, moment), 0.0, 0.012)
          << tempo << " at " << rate;
    });
    EXPECT_TRUE(tracker.found());
    EXPECT_NEAR(tracker.tempo(), tempo, 0.3) << rate;
    EXPECT_GT(tracker.confidence(), 0.85);
    EXPECT_NEAR(count, (song.beats.back() - 8.0) * tempo / 60.0, 1.5);
    EXPECT_NEAR(tracker.beatAt(3.0) + 1.0,
                tracker.beatAt(3.0 + 60.0 / tracker.tempo()), 1e-9);
  }
}

// The same music, counted at half and at twice its tempo.
TEST(PhBeatTrackerTest, TheRangeSaysWhichTempoIsMeant) {
  Song song;
  song.play(87.0, 24);
  for (const double slowest : {75.0, 100.0}) {
    PhBeatTracker tracker;
    tracker.setRange(slowest, 2.0 * slowest);
    track(tracker, song.sound, 48000, [](double) {});
    EXPECT_NEAR(tracker.tempo(), slowest < 87.0 ? 87.0 : 174.0, 0.6);
  }
}

TEST(PhBeatTrackerTest, GoesOnThroughAPause) {
  Song song;
  song.play(120.0, 24);
  song.play(120.0, 4, /*silent=*/true);
  song.play(120.0, 8);
  PhBeatTracker tracker;
  std::vector<double> told;
  track(tracker, song.sound, 48000,
        [&](double moment) { told.push_back(moment); });
  std::erase_if(told, [](double moment) { return moment < 8.0; });
  ASSERT_GT(told.size(), 15u);
  for (size_t i = 1; i < told.size(); ++i)
    EXPECT_NEAR(told[i] - told[i - 1], 0.5, 0.02) << told[i];
}

TEST(PhBeatTrackerTest, GoesAlongWithAnotherSong) {
  Song song;
  song.play(128.0, 100);
  song.play(100.0, 30);
  const double from = song.beats[100] + 10.0;
  PhBeatTracker tracker;
  int count = 0;
  track(tracker, song.sound, 48000, [&](double moment) {
    if (moment < from || isOver(song, moment))
      return;
    ++count;
    EXPECT_NEAR(fromNearest(song.beats, moment), 0.0, 0.02);
  });
  EXPECT_GE(count, 10);
  EXPECT_NEAR(tracker.tempo(), 100.0, 0.5);
}

TEST(PhBeatTrackerTest, NoiseHasNoBeat) {
  for (const double floor : {0.0, 0.1}) {
    PhBeatTracker tracker;
    int count = 0;
    track(tracker, hits({}, 20.0, floor), 48000, [&](double) { ++count; });
    EXPECT_EQ(count, 0);
    EXPECT_FALSE(tracker.found());
  }
}

// Both halves are as loud: either may be the beat, until somebody says.
TEST(PhBeatTrackerTest, ATapSaysWhichIsTheBeat) {
  std::vector<double> times;
  for (int i = 0; i < 80; ++i)
    times.push_back(0.4 + 0.3 * i);
  const std::vector<float> sound = hits(times, 24.0, 0.001);
  for (const double beat : {times[0], times[1]}) {
    std::vector<double> beats;
    for (int i = 0; i < 40; ++i)
      beats.push_back(beat + 0.6 * i);
    PhBeatTracker tracker;
    const std::span all(sound);
    track(tracker, all.first(480000), 48000, [](double) {});
    ASSERT_TRUE(tracker.found());
    EXPECT_NEAR(tracker.tempo(), 100.0, 0.5);
    // By a finger, which is a little late.
    tracker.tap(beats[16] + 0.04);
    int count = 0;
    track(tracker, all.subspan(480000), 48000, [&](double moment) {
      if (++count > 1)
        EXPECT_NEAR(fromNearest(beats, moment), 0.0, 0.03);
    });
    EXPECT_GE(count, 20);
  }
}

TEST(PhSoundAnalysisNodes, HearAMicrophone) {
  PhGraphScene scene;
  auto *pitch = static_cast<PhAudioPitchNode *>(
      scene.graph().addNode(std::make_shared<PhAudioPitchNode>()));
  auto *onset = static_cast<PhAudioOnsetNode *>(
      scene.graph().addNode(std::make_shared<PhAudioOnsetNode>()));
  scene.start();
  const std::vector<float> sound = hits({0.2, 0.6}, 1.0, 0.0);
  int fired = 0;
  uint64_t last = onset->findOutput("onset")->revision();
  for (size_t at = 0; at + 800 <= sound.size(); at += 800) {
    const PhVariant block(std::make_shared<PhAudioBuffer>(
        std::vector<float>(sound.begin() + static_cast<std::ptrdiff_t>(at),
                           sound.begin() + static_cast<std::ptrdiff_t>(at) +
                               800),
        1, 48000));
    pitch->findInput("audio")->setValue(block);
    onset->findInput("audio")->setValue(block);
    scene.update(1.0 / 60.0);
    if (const uint64_t now = onset->findOutput("onset")->revision();
        now != last) {
      last = now;
      ++fired;
    }
  }
  EXPECT_EQ(fired, 2);
  EXPECT_GT(onset->findOutput("strength")->value().toDouble(), 0.0);

  std::vector<float> note = tone(440.0, 9600, 48000, {0.3});
  pitch->findInput("audio")->setValue(
      PhVariant(std::make_shared<PhAudioBuffer>(std::move(note), 1, 48000)));
  scene.update(0.02);
  EXPECT_TRUE(pitch->findOutput("found")->value().toBool());
  EXPECT_NEAR(pitch->findOutput("frequency")->value().toDouble(), 440.0, 0.5);
  EXPECT_NEAR(pitch->findOutput("note")->value().toDouble(), 69.0, 0.02);

  // It has ended; the note is still what it was.
  pitch->findInput("audio")->setValue(PhVariant());
  for (int i = 0; i < 20; ++i)
    scene.update(0.02);
  EXPECT_FALSE(pitch->findOutput("found")->value().toBool());
  EXPECT_NEAR(pitch->findOutput("note")->value().toDouble(), 69.0, 0.02);
  scene.stop();
}

// A pulse for each beat, in the frame it is in, or as much sooner as it says.
TEST(PhSoundAnalysisNodes, ABeatIsAPulse) {
  Song song;
  song.play(120.0, 30);
  for (const double ahead : {0.0, 0.1}) {
    PhGraphScene scene;
    auto *tracker = static_cast<PhBeatTrackerNode *>(
        scene.graph().addNode(std::make_shared<PhBeatTrackerNode>()));
    tracker->setAhead(ahead);
    scene.start();
    int fired = 0;
    uint64_t last = tracker->findOutput("beat")->revision();
    const auto play = [&](PhVariant block) {
      tracker->findInput("audio")->setValue(std::move(block));
      scene.update(1.0 / 60.0);
      const uint64_t now = tracker->findOutput("beat")->revision();
      return std::exchange(last, now) != now;
    };
    for (size_t at = 0; at + 800 <= song.sound.size(); at += 800) {
      const auto from = song.sound.begin() + static_cast<std::ptrdiff_t>(at);
      const bool beat = play(PhVariant(std::make_shared<PhAudioBuffer>(
          std::vector<float>(from, from + 800), 1, 48000)));
      const double moment = static_cast<double>(at + 800) / 48000.0;
      if (!beat || moment < 6.0 || isOver(song, moment + ahead))
        continue;
      ++fired;
      EXPECT_NEAR(fromNearest(song.beats, moment + ahead), 0.01, 0.02);
      EXPECT_LT(tracker->findOutput("phase")->value().toDouble(), 0.1);
    }
    EXPECT_NEAR(fired, 18, 1);
    EXPECT_TRUE(tracker->findOutput("found")->value().toBool());
    EXPECT_NEAR(tracker->findOutput("tempo")->value().toDouble(), 120.0, 0.3);

    // It has ended: no more beats, and the tempo is still what it was.
    int after = 0;
    for (int i = 0; i < 120; ++i)
      after += play(PhVariant()) ? 1 : 0;
    EXPECT_LE(after, 1);
    EXPECT_FALSE(tracker->findOutput("found")->value().toBool());
    EXPECT_NEAR(tracker->findOutput("tempo")->value().toDouble(), 120.0, 0.3);
    scene.stop();
  }
}

TEST(PhSoundAnalysisNodes, ListenToAPatch) {
  PhGraphScene scene;
  PhGraphContainer &container = scene.graph().rootContainer();
  auto in = std::make_shared<PhSignalMixInputNode>();
  auto pitch = std::make_shared<PhAudioPitchNode>();
  auto loudness = std::make_shared<PhSignalLoudnessNode>();
  scene.graph().addNode(in);
  scene.graph().addNode(pitch);
  scene.graph().addNode(loudness);
  ASSERT_NE(
      container.connect(in->findOutput("out"), pitch->findInput("signal")),
      nullptr);
  ASSERT_NE(container.connect(in->findOutput("out"), loudness->findInput("in")),
            nullptr);
  PhSignalChainBuild build = phBuildSignalChain(container, {});
  ASSERT_TRUE(build.error.empty()) << build.error;
  std::vector<float> sound;
  for (const float x : tone(1000.0, 48000, 48000, {gainOf(-23.0)}))
    sound.insert(sound.end(), {x, x});
  const std::vector<float> before = sound;
  build.chain->processInterleaved(sound.data(), 2, 48000);
  EXPECT_EQ(sound, before);
  pitch->process();
  loudness->process();
  EXPECT_NEAR(pitch->findOutput("frequency")->value().toDouble(), 1000.0, 1.0);
  const auto reading = [&](const char *name) {
    return loudness->findOutput(name)->value().toDouble();
  };
  EXPECT_NEAR(reading("momentary"), -23.0, 0.1);
  EXPECT_NEAR(reading("integrated"), -23.0, 0.1);

  loudness->findInput("reset")->setValue(uint64_t{1});
  loudness->process();
  std::vector<float> quiet(9600);
  build.chain->processInterleaved(quiet.data(), 2, 4800);
  loudness->process();
  EXPECT_NEAR(reading("integrated"), -120.0, 0.1);
}
