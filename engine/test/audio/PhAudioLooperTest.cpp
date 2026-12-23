#include <audio/dsp/PhAudioLooper.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include <gtest/gtest.h>

// A loop recorded, played and recorded over, block by block, with the clock as
// a test wants it.
namespace {

using Command = PhAudioLooperCommand;
using State = PhAudioLooperState;
using Sound = std::vector<float>;

constexpr int kRate = 48000;
constexpr int kBlock = 128;
constexpr int kFade = 240;

struct Rig {
  std::shared_ptr<PhAudioLooperLink> link =
      std::make_shared<PhAudioLooperLink>();
  std::unique_ptr<PhAudioLooper> looper;
  std::array<float, PhAudioLooper::SettingCount> settings{0, 0, 1, 0, 0};
  double longest = 10.0;
  int undos = 2;
  double tempo = 0.0; // 0: the clock stands
  double quarter = 0.0;
  int64_t now = 0;
  // What is played into it, by the frame.
  std::function<float(int64_t)> in = [](int64_t) { return 0.0f; };
  std::function<float(int64_t)> pedal;
  Sound phase; // of the last play()

  void make() {
    auto made = std::make_unique<PhAudioLooper>(link, longest, undos);
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    setup.inputChannels = 2;
    setup.outputChannels = 2;
    made->prepare(setup);
    if (looper)
      made->takeOver(*looper);
    looper = std::move(made);
  }
  void tell(Command command) {
    if (!looper) // which hears nothing of what was said before it was there
      make();
    link->tell(command);
  }
  State state() const { return link->state.load(); }

  Sound play(int64_t frames) {
    if (!looper)
      make();
    Sound out;
    phase.clear();
    while (frames > 0) {
      const int count = static_cast<int>(std::min<int64_t>(frames, kBlock));
      std::array<float, kBlock> sound{}, press{}, heard{}, along{};
      for (int f = 0; f < count; ++f) {
        sound[static_cast<size_t>(f)] = in(now + f);
        press[static_cast<size_t>(f)] = pedal ? pedal(now + f) : 0.0f;
      }
      const std::array<const float *, 2> inputs{sound.data(), press.data()};
      const std::array<float *, 2> outputs{heard.data(), along.data()};
      const std::array<PhAudioPort, 2> from{
          {{0, 1, true}, {1, 1, pedal != nullptr}}};
      const std::array<PhAudioPort, 2> to{{{0, 1, true}, {1, 1, true}}};
      PhAudioProcessBlock block;
      block.input = inputs.data();
      block.output = outputs.data();
      block.inputChannels = block.outputChannels = 2;
      block.frames = count;
      block.params = settings.data();
      block.paramCount = static_cast<int>(settings.size());
      block.inputPorts = from.data();
      block.outputPorts = to.data();
      block.inputPortCount = block.outputPortCount = 2;
      block.transport.playing = tempo > 0.0;
      block.transport.quarter = quarter;
      block.transport.perFrame = tempo / 60.0 / kRate;
      looper->process(block);
      out.insert(out.end(), heard.begin(), heard.begin() + count);
      phase.insert(phase.end(), along.begin(), along.begin() + count);
      quarter += block.transport.perFrame * count;
      now += count;
      frames -= count;
    }
    return out;
  }
};

float numbered(int64_t frame) { return static_cast<float>(frame) / 65536.0f; }

std::function<float(int64_t)> sine(double hz, double level) {
  return [=](int64_t frame) {
    return static_cast<float>(
        level * std::sin(2.0 * std::numbers::pi * hz * double(frame) / kRate));
  };
}
float steepest(const Sound &sound) {
  float most = 0.0f;
  for (size_t f = 1; f < sound.size(); ++f)
    most = std::max(most, std::abs(sound[f] - sound[f - 1]));
  return most;
}
float loudest(const Sound &sound) {
  float most = 0.0f;
  for (const float x : sound)
    most = std::max(most, std::abs(x));
  return most;
}

} // namespace

TEST(PhAudioLooper, PlaysWhatWasRecorded) {
  Rig rig;
  rig.in = numbered;
  EXPECT_EQ(loudest(rig.play(1280)), 0.0f);
  rig.tell(Command::Record);
  EXPECT_EQ(loudest(rig.play(9600)), 0.0f) << "nothing to hear yet";
  EXPECT_EQ(rig.state(), State::Recording);
  rig.tell(Command::Record);
  const Sound sound = rig.play(3 * 9600);
  EXPECT_EQ(rig.state(), State::Playing);
  EXPECT_DOUBLE_EQ(rig.link->length.load(), 0.2);
  EXPECT_EQ(rig.link->passes.load(), 3u);
  for (int f = kFade; f < 3 * 9600; ++f) {
    const int place = f % 9600;
    // At the seam it goes over from what came after the end.
    const float after = std::max(0.0f, 1.0f - float(place + 1) / kFade);
    const float expected = numbered(1280 + place) * (1.0f - after) +
                           numbered(1280 + 9600 + place) * after;
    ASSERT_NEAR(sound[static_cast<size_t>(f)], expected, 1e-5f) << f;
    ASSERT_NEAR(rig.phase[static_cast<size_t>(f)], place / 9600.0f, 1e-6f);
  }
  rig.tell(Command::Stop);
  EXPECT_NE(loudest(rig.play(kFade)), 0.0f);
  EXPECT_EQ(loudest(rig.play(9600)), 0.0f);
  EXPECT_EQ(rig.state(), State::Stopped);
  // From the top.
  rig.tell(Command::Play);
  EXPECT_NEAR(rig.play(9600)[1000], numbered(1280 + 1000), 1e-5f);
}

TEST(PhAudioLooper, NothingClicks) {
  // In a sine of 110 Hz and 0.5 one sample is at most 0.0072 from the next.
  // The loop is no whole number of its waves.
  Rig rig;
  rig.in = sine(110.0, 0.5);
  rig.tell(Command::Record);
  Sound all = rig.play(20480);
  const auto then = [&](Command command, int64_t frames) {
    rig.tell(command);
    const Sound sound = rig.play(frames);
    all.insert(all.end(), sound.begin(), sound.end());
  };
  then(Command::Record, 50000);
  then(Command::Record, 30080); // over it
  then(Command::Record, 50000);
  then(Command::Undo, 5000);
  then(Command::Redo, 5000);
  then(Command::Stop, 5000);
  then(Command::Record, 45000); // over it, from the top
  then(Command::Undo, 5000);
  then(Command::Clear, 5000);
  EXPECT_GT(loudest(all), 0.8f);
  EXPECT_LT(steepest(all), 0.03f);
  EXPECT_EQ(rig.state(), State::Empty);
  EXPECT_EQ(rig.link->length.load(), 0.0);
}

TEST(PhAudioLooper, LayersAreAddedAndTakenBack) {
  Rig rig;
  float level = 0.1f;
  rig.in = [&](int64_t) { return level; };
  rig.tell(Command::Record);
  // Longer than is copied in a few blocks.
  const int64_t size = 128 * 1500;
  rig.play(size);
  rig.tell(Command::Record);
  level = 0.0f;
  rig.play(size);
  const auto heard = [&] {
    return rig.play(size)[static_cast<size_t>(size / 2)];
  };
  EXPECT_NEAR(heard(), 0.1f, 1e-6f);

  const auto layer = [&](float loud) {
    level = loud;
    rig.tell(Command::Record);
    rig.play(size);
    level = 0.0f;
    rig.tell(Command::Record);
    rig.play(size);
  };
  layer(0.2f);
  EXPECT_NEAR(heard(), 0.3f, 1e-6f);
  EXPECT_EQ(rig.link->undos.load(), 1);
  layer(0.4f);
  EXPECT_NEAR(heard(), 0.7f, 1e-6f);
  rig.tell(Command::Undo);
  EXPECT_NEAR(heard(), 0.3f, 1e-6f);
  rig.tell(Command::Undo);
  EXPECT_NEAR(heard(), 0.1f, 1e-6f);
  rig.tell(Command::Undo); // the first one stays
  EXPECT_NEAR(heard(), 0.1f, 1e-6f);
  EXPECT_EQ(rig.link->redos.load(), 2);
  rig.tell(Command::Redo);
  EXPECT_NEAR(heard(), 0.3f, 1e-6f);
  layer(0.05f);
  EXPECT_NEAR(heard(), 0.35f, 1e-6f);
  EXPECT_EQ(rig.link->redos.load(), 0) << "what was taken back is gone";

  // The oldest step goes when there are more layers than steps.
  layer(0.1f);
  layer(0.1f);
  EXPECT_NEAR(heard(), 0.55f, 1e-6f);
  EXPECT_EQ(rig.link->undos.load(), 2);
  rig.tell(Command::Undo);
  rig.tell(Command::Undo);
  EXPECT_NEAR(heard(), 0.35f, 1e-6f);

  // Half of it, and half of that, stays with each time round.
  rig.settings[PhAudioLooper::Keep] = 0.5f;
  layer(0.0f);
  EXPECT_NEAR(heard(), 0.175f, 1e-3f);
  rig.settings[PhAudioLooper::Keep] = 0.0f;
  layer(0.25f);
  EXPECT_NEAR(heard(), 0.25f, 1e-6f) << "in its place";
}

TEST(PhAudioLooper, ALayerTakenBackAtOnceIsNowhere) {
  Rig rig;
  float level = 0.1f;
  rig.in = [&](int64_t) { return level; };
  rig.settings[PhAudioLooper::Later] = 0.1f;
  rig.tell(Command::Record);
  const int64_t size = 128 * 1500;
  rig.play(size);
  rig.tell(Command::Record);
  rig.play(size);
  level = 0.5f;
  // Before a sound of it has even come in, and before the take is copied.
  rig.tell(Command::Record);
  rig.play(1280);
  rig.tell(Command::Undo);
  for (const float x : rig.play(2 * size))
    ASSERT_NEAR(x, 0.1f, 1e-3f);
  // Twice in a moment is one layer.
  for (int i = 0; i < 4; ++i) {
    rig.tell(Command::Record);
    rig.play(640);
  }
  EXPECT_EQ(rig.link->undos.load(), 1);
  rig.play(size);
  EXPECT_GT(loudest(rig.play(size)), 0.55f);
  rig.tell(Command::Undo);
  rig.play(size);
  EXPECT_LT(loudest(rig.play(size)), 0.101f);
}

TEST(PhAudioLooper, KeepsToTheClock) {
  Rig rig;
  rig.tempo = 117.3; // a bar is 98209.7 frames
  const double bar = 4.0 / (rig.tempo / 60.0 / kRate);
  // A click on each quarter, and the first comes before the pedal is pressed.
  rig.in = [&](int64_t frame) {
    const double since = std::fmod(double(frame), bar / 4.0);
    return since < 400.0 && double(frame) < 3.0 * bar + 5000.0 ? 1.0f : 0.0f;
  };
  rig.settings[PhAudioLooper::Quantize] = float(PhAudioLooper::Wait::Bar);
  rig.play(std::llround(bar) + 3000); // 63 ms late
  rig.tell(Command::Record);
  rig.play(kBlock);
  EXPECT_EQ(rig.state(), State::Recording);
  // Early this time: it goes on to the bar.
  rig.play(std::llround(3.0 * bar) - 9000 - rig.now);
  rig.tell(Command::Record);
  rig.play(8000);
  EXPECT_EQ(rig.state(), State::Recording);
  rig.play(8000);
  EXPECT_EQ(rig.state(), State::Playing);
  EXPECT_NEAR(rig.link->length.load() * kRate, 2.0 * bar, 1e-4);

  // A hundred times round it is still with the clock.
  rig.play(std::llround(203.0 * bar) - rig.now);
  const Sound sound = rig.play(2000);
  EXPECT_NEAR(sound[300], 1.0f, 1e-3f) << "what was played before the pedal";
  EXPECT_NEAR(sound[500], 0.0f, 1e-3f);
  const auto first =
      std::ranges::find_if(sound, [](float x) { return x > .5f; });
  // Within a frame or two, and loud at once: the click at its end goes on
  // into the one at its beginning.
  EXPECT_LE(first - sound.begin(), 2);
}

TEST(PhAudioLooper, WaitsForABeatAndEndsByItself) {
  Rig rig;
  rig.tempo = 120.0; // a beat is 24000 frames
  rig.in = numbered;
  rig.settings[PhAudioLooper::Quantize] = float(PhAudioLooper::Wait::Beat);
  rig.settings[PhAudioLooper::Bars] = 1.0f;
  rig.play(12800);
  rig.tell(Command::Record);
  rig.play(1280);
  EXPECT_EQ(rig.state(), State::Waiting);
  rig.tell(Command::Record);
  rig.play(1280);
  EXPECT_EQ(rig.state(), State::Empty) << "never mind";
  rig.tell(Command::Record);
  rig.play(24000 + 128 - rig.now);
  EXPECT_EQ(rig.state(), State::Recording);
  rig.play(24000 + 96000 - rig.now - 1);
  EXPECT_EQ(rig.state(), State::Recording);
  const Sound sound = rig.play(96000);
  EXPECT_EQ(rig.state(), State::Playing);
  EXPECT_NEAR(rig.link->length.load(), 2.0, 1e-9);
  EXPECT_NEAR(sound[5001], numbered(24000 + 5000), 1e-5f);

  // With no clock there is nothing to wait for.
  rig.tell(Command::Clear);
  rig.play(1280);
  rig.tempo = 0.0;
  rig.tell(Command::Record);
  rig.play(1280);
  EXPECT_EQ(rig.state(), State::Recording);
}

TEST(PhAudioLooper, PutsWhatComesInLateWhereItWasPlayed) {
  // Someone plays along: what they play with the click comes in 50 ms later.
  constexpr int kLater = 2400;
  Rig rig;
  rig.settings[PhAudioLooper::Later] = 0.05f;
  rig.in = [](int64_t frame) {
    const int64_t played = frame - kLater;
    return played >= 0 && (played + 24000 - 6000) % 24000 < 1000 ? 0.25f : 0.0f;
  };
  rig.tell(Command::Record);
  rig.play(24064);
  rig.tell(Command::Record);
  const Sound once = rig.play(24064);
  EXPECT_NEAR(once[6500], 0.25f, 1e-6f);
  EXPECT_EQ(once[5900], 0.0f);
  EXPECT_EQ(once[7100], 0.0f);
}

TEST(PhAudioLooper, APedalIsHeardAtItsSample) {
  Rig rig;
  rig.in = numbered;
  rig.pedal = [](int64_t frame) {
    return (frame >= 1003 && frame < 2000) || frame >= 6017 ? 1.0f : 0.0f;
  };
  const Sound sound = rig.play(20000);
  EXPECT_NEAR(rig.link->length.load() * kRate, 6017.0 - 1003.0, 1e-9);
  EXPECT_NEAR(sound[6017 + 1000], numbered(1003 + 1000), 1e-5f);
}

TEST(PhAudioLooper, EndsWhereThereIsNoMoreRoomAndOutlivesAnEdit) {
  Rig rig;
  rig.longest = 0.5;
  rig.in = numbered;
  rig.tell(Command::Record);
  rig.play(30000);
  EXPECT_EQ(rig.state(), State::Playing);
  EXPECT_NEAR(rig.link->length.load(), 0.5, 1e-9);
  rig.make(); // as when something else in the patch is wired
  const float before = rig.play(24000)[1000];
  rig.make();
  EXPECT_FLOAT_EQ(rig.play(24000)[1000], before);
  EXPECT_EQ(rig.state(), State::Playing);
  rig.longest = 0.6;
  rig.make();
  rig.play(128);
  EXPECT_EQ(rig.state(), State::Empty);

  // Stopped while it records, it is kept and not played.
  rig.tell(Command::Record);
  rig.play(9600);
  rig.tell(Command::Stop);
  EXPECT_EQ(loudest(rig.play(9600)), 0.0f);
  EXPECT_EQ(rig.state(), State::Stopped);
  EXPECT_NEAR(rig.link->length.load(), 0.2, 1e-9);
}

TEST(PhAudioLooper, WhateverIsPressedItGoesOn) {
  std::mt19937 chance(7);
  const auto any = [&](int below) {
    return static_cast<int>(chance() % below);
  };
  for (int run = 0; run < 60; ++run) {
    Rig rig;
    rig.longest = 0.1 + 0.1 * any(10);
    rig.undos = any(4);
    rig.tempo = any(3) == 0 ? 0.0 : 40.0 + any(400);
    rig.in = sine(100.0 + any(900), 0.1);
    rig.settings = {float(any(3)), float(any(3)), 0.5f * float(any(3)), 0.0f,
                    0.05f * float(any(11))};
    for (int step = 0; step < 200; ++step) {
      rig.tell(static_cast<Command>(any(20) == 0 ? 5 : any(5)));
      if (any(30) == 0)
        rig.quarter = any(100);
      if (any(30) == 0)
        rig.settings[PhAudioLooper::Later] = 0.05f * float(any(11));
      if (any(30) == 0)
        rig.make();
      for (const float x : rig.play(1 + any(6000)))
        ASSERT_TRUE(std::isfinite(x) && std::abs(x) < 25.0f) << run;
      for (const float x : rig.phase)
        ASSERT_TRUE(x >= 0.0f && x < 1.0f) << run;
    }
  }
}

TEST(PhAudioLooper, CostsLittle) {
  Rig rig;
  rig.longest = 60.0;
  rig.in = sine(110.0, 0.5);
  rig.tell(Command::Record);
  rig.play(40 * kRate);
  rig.tell(Command::Record);
  rig.play(kBlock);
  rig.tell(Command::Record);
  double most = 0.0;
  for (int i = 0; i < 1000; ++i) {
    const auto begin = std::chrono::steady_clock::now();
    rig.play(kBlock);
    most = std::max(most, std::chrono::duration<double, std::micro>(
                              std::chrono::steady_clock::now() - begin)
                              .count());
  }
  std::printf("the slowest block of 128 while a take is copied: %.0f us\n",
              most);
  EXPECT_LT(most, 20000.0);
}
