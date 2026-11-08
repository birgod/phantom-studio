#include "PhLtc.hpp"
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <gtest/gtest.h>
#include <random>
#include <vector>

namespace {

constexpr double kRate = 48000.0;

struct Wav {
  std::vector<float> samples; // first channel
  int sampleRate = 0;
};

// 16-bit PCM only: the files below are.
Wav readWav(const std::string &path) {
  Wav wav;
  std::ifstream file(path, std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
  if (bytes.size() < 44)
    return wav;
  int channels = 1;
  size_t at = 12;
  while (at + 8 <= bytes.size()) {
    const std::string id(bytes.data() + at, 4);
    uint32_t size = 0;
    std::memcpy(&size, bytes.data() + at + 4, 4);
    if (id == "fmt ") {
      uint16_t c = 0;
      std::memcpy(&c, bytes.data() + at + 10, 2);
      channels = c;
      std::memcpy(&wav.sampleRate, bytes.data() + at + 12, 4);
    } else if (id == "data") {
      const size_t count =
          std::min<size_t>(size, bytes.size() - at - 8) / 2 / channels;
      for (size_t i = 0; i < count; ++i) {
        int16_t s = 0;
        std::memcpy(&s, bytes.data() + at + 8 + i * 2 * channels, 2);
        wav.samples.push_back(static_cast<float>(s) / 32768.0f);
      }
      break;
    }
    at += 8 + size + (size & 1);
  }
  return wav;
}

std::vector<PhLtcFrame> decode(const std::vector<float> &samples,
                               double rate = kRate, int block = 512) {
  PhLtcDecoder decoder(rate);
  std::vector<PhLtcFrame> frames;
  for (size_t at = 0; at < samples.size(); at += block) {
    const int n = static_cast<int>(std::min<size_t>(block, samples.size() - at));
    decoder.write(samples.data() + at, n);
    PhLtcFrame frame;
    while (decoder.next(frame))
      frames.push_back(frame);
  }
  EXPECT_EQ(decoder.rejected(), 0);
  return frames;
}

std::vector<float> encode(PhFrameRate rate, bool drop, double position,
                          double speed, int samples, double sampleRate = kRate,
                          float level = 0.5f) {
  PhLtcEncoder encoder(sampleRate);
  encoder.setRate(rate, drop);
  encoder.setLevel(level);
  std::vector<float> out(static_cast<size_t>(samples));
  encoder.render(out.data(), samples, position,
                 speed / encoder.samplesPerFrame());
  return out;
}

int64_t frameNumber(const PhLtcFrame &f) {
  return f.timecode.toFrameNumber();
}

// Counted at 25 whatever the decoder guessed the rate to be: before a second
// has rolled over, a 25 fps code played fast is taken for 30.
int64_t labelAt25(const PhLtcFrame &f) {
  const PhTimecode &t = f.timecode;
  return ((t.hours() * 60 + t.minutes()) * 60 + t.seconds()) * 25 + t.frames();
}

} // namespace

TEST(PhLtcTest, BitsAreWhereSmpteSaysTheyAre) {
  PhTimecode tc(12, 34, 56, 27, PhFrameRate::Fps_2997, true);
  tc.setUserBits(0x87654321);
  const uint64_t data = phLtcPack(tc);
  auto bits = [&](int first, int count) {
    return static_cast<int>((data >> first) & ((1u << count) - 1));
  };
  EXPECT_EQ(bits(0, 4), 7);  // frame units
  EXPECT_EQ(bits(8, 2), 2);  // frame tens
  EXPECT_EQ(bits(10, 1), 1); // drop frame
  EXPECT_EQ(bits(16, 4), 6);
  EXPECT_EQ(bits(24, 3), 5);
  EXPECT_EQ(bits(32, 4), 4);
  EXPECT_EQ(bits(40, 3), 3);
  EXPECT_EQ(bits(48, 4), 2);
  EXPECT_EQ(bits(56, 2), 1);
  EXPECT_EQ(bits(4, 4), 0x1); // user bits, first group lowest
  EXPECT_EQ(bits(12, 4), 0x2);
  EXPECT_EQ(bits(60, 4), 0x8);

  PhTimecode back;
  ASSERT_TRUE(phLtcUnpack(data, back, PhFrameRate::Fps_2997));
  EXPECT_EQ(back.toString(), "12:34:56;27");
  EXPECT_EQ(back.userBits(), 0x87654321u);
}

TEST(PhLtcTest, EveryFrameHasAnEvenNumberOfOnes) {
  // With the sync word's thirteen, so every frame starts on the same edge.
  std::mt19937 random(7);
  for (const auto rate : {PhFrameRate::Fps_25, PhFrameRate::Fps_30}) {
    for (int i = 0; i < 2000; ++i) {
      PhTimecode tc = PhTimecode::fromFrameNumber(random() % 2000000, rate);
      tc.setUserBits(random());
      const uint64_t data = phLtcPack(tc);
      EXPECT_EQ((std::popcount(data) + 13) % 2, 0);
      // The polarity bit is the only one added.
      PhTimecode back;
      ASSERT_TRUE(phLtcUnpack(data, back, rate));
      EXPECT_EQ(back.toString(), tc.toString());
    }
  }
}

TEST(PhLtcTest, ReadsAFileAnotherProgramWrote) {
  // 30 fps from 00:10:00:00, written by a generator of somebody else's.
  const Wav wav = readWav(PH_LTC_TEST_DATA "/ltc_30fps_10h.wav");
  ASSERT_EQ(wav.sampleRate, 48000);
  const auto frames = decode(wav.samples, wav.sampleRate);
  ASSERT_GE(frames.size(), 58u);
  EXPECT_EQ(frames.front().timecode.toString().substr(0, 8), "00:10:00");
  for (size_t i = 1; i < frames.size(); ++i) {
    EXPECT_EQ(frameNumber(frames[i]), frameNumber(frames[i - 1]) + 1);
    EXPECT_FALSE(frames[i].reverse);
    EXPECT_NEAR(frames[i].lengthSamples, 1600.0, 2.0);
    EXPECT_NEAR(frames[i].startSample - frames[i - 1].startSample, 1600.0,
                1.0);
  }
}

TEST(PhLtcTest, ReadsNothingFromTheNoiseFloorThenTheCode) {
  // A second of a quiet input's dither, then the code: nothing is read before
  // it, and it is read from its first frames.
  const Wav wav = readWav(PH_LTC_TEST_DATA "/ltc_after_noise_floor.wav");
  ASSERT_EQ(wav.samples.size(), 96000u);
  const auto frames = decode(wav.samples, wav.sampleRate);
  ASSERT_GE(frames.size(), 28u);
  EXPECT_GE(frames.front().startSample, 48000.0);
  EXPECT_LE(frames.front().startSample, 48000.0 + 2 * 1600.0);
  for (size_t i = 1; i < frames.size(); ++i)
    EXPECT_EQ(frameNumber(frames[i]), frameNumber(frames[i - 1]) + 1);
}

TEST(PhLtcTest, WhatIsWrittenIsReadAtEveryRate) {
  for (const auto &[rate, drop, fps] :
       {std::tuple{PhFrameRate::Fps_24, false, 24},
        std::tuple{PhFrameRate::Fps_25, false, 25},
        std::tuple{PhFrameRate::Fps_2997, true, 30},
        std::tuple{PhFrameRate::Fps_30, false, 30}}) {
    // Over midnight, and over a dropped minute.
    const PhTimecode from(23, 59, 58, 0, rate, drop);
    const double position = static_cast<double>(from.toFrameNumber());
    const auto samples = encode(rate, drop, position, 1.0, 48000 * 3);
    const auto frames = decode(samples);
    ASSERT_GE(frames.size(), static_cast<size_t>(fps * 3 - 2));
    const double perFrame =
        kRate / phFrameRateToRatio(rate, 0).toFps();
    for (const auto &f : frames) {
      const int64_t k =
          (f.timecode.toFrameNumber() - from.toFrameNumber() +
           from.framesPerDay()) %
          from.framesPerDay();
      // Each frame begins where it was written to, to well under a sample.
      EXPECT_NEAR(f.startSample, k * perFrame, 0.3) << f.timecode.toString();
      EXPECT_EQ(f.timecode.rate(), rate);
      EXPECT_EQ(f.timecode.isDropFrame(), drop);
    }
    for (size_t i = 1; i < frames.size(); ++i)
      EXPECT_EQ(frames[i].timecode,
                frames[i - 1].timecode.plusFrames(1));
  }
}

TEST(PhLtcTest, ReadsAtAnySpeedAndBackwards) {
  for (const double speed : {0.2, 0.5, 1.7, 3.0, -1.0, -0.4}) {
    const double seconds = std::max(2.0, 3.0 / std::abs(speed));
    const auto samples =
        encode(PhFrameRate::Fps_25, false, 2500.0, speed,
               static_cast<int>(kRate * seconds));
    const auto frames = decode(samples);
    ASSERT_GE(frames.size(), 20u) << speed;
    for (size_t i = 1; i < frames.size(); ++i) {
      EXPECT_EQ(frames[i].reverse, speed < 0.0);
      EXPECT_EQ(labelAt25(frames[i]) - labelAt25(frames[i - 1]),
                speed > 0.0 ? 1 : -1)
          << speed;
      EXPECT_NEAR(frames[i].lengthSamples, 1920.0 / std::abs(speed),
                  2.0 / std::abs(speed));
    }
  }
}

TEST(PhLtcTest, ReadsQuietlyAndInverted) {
  std::mt19937 random(3);
  std::normal_distribution<float> hiss(0.0f, 0.002f);
  auto samples = encode(PhFrameRate::Fps_30, false, 0.0, 1.0, 96000, kRate,
                        -0.03f); // upside down, -30 dBFS
  for (float &s : samples)
    s += hiss(random) + 0.2f; // and off-centre
  const auto frames = decode(samples);
  EXPECT_GE(frames.size(), 55u);
}

TEST(PhLtcTest, HissIsNotACode) {
  std::mt19937 random(5);
  std::normal_distribution<float> hiss(0.0f, 0.0003f);
  std::vector<float> samples(48000 * 3);
  for (float &s : samples)
    s = hiss(random);
  PhLtcDecoder decoder(kRate);
  decoder.write(samples.data(), static_cast<int>(samples.size()));
  PhLtcFrame frame;
  EXPECT_FALSE(decoder.next(frame));
}

TEST(PhLtcTest, ReadsAfterAGapAndAtOtherSampleRates) {
  for (const double rate : {44100.0, 96000.0}) {
    auto a = encode(PhFrameRate::Fps_25, false, 100.0, 1.0,
                    static_cast<int>(rate), rate);
    const auto b = encode(PhFrameRate::Fps_25, false, 9000.0, 1.0,
                          static_cast<int>(rate), rate);
    a.resize(a.size() + static_cast<size_t>(rate / 2), 0.0f);
    a.insert(a.end(), b.begin(), b.end());
    const auto frames = decode(a, rate);
    bool sawJump = false;
    for (const auto &f : frames)
      sawJump |= frameNumber(f) >= 9000;
    EXPECT_TRUE(sawJump) << rate;
    EXPECT_GE(frames.size(), 44u) << rate;
  }
}

TEST(PhLtcTest, TellsTheRateFromWhereTheLabelsRollOver) {
  // 25 frames played fast enough to sound like 30.
  const auto samples =
      encode(PhFrameRate::Fps_25, false, 20.0, 1.2, 48000 * 2);
  PhLtcDecoder decoder(kRate);
  decoder.write(samples.data(), static_cast<int>(samples.size()));
  EXPECT_EQ(decoder.nominalFps(), 25);
  PhLtcFrame frame, last;
  while (decoder.next(frame))
    last = frame;
  EXPECT_EQ(last.timecode.rate(), PhFrameRate::Fps_25);
}

TEST(PhLtcTest, ASourceSoundsTheCodeItIsTold) {
  PhLtcSource source(kRate, nullptr);
  source.setRate(PhFrameRate::Fps_25, false);
  source.setLevel(0.5f);
  const double start = PhTimecode(1, 0, 0, 0, PhFrameRate::Fps_25)
                           .toFrameNumber();
  source.follow(0, start, 1.0, true);

  std::vector<float> mono;
  std::vector<float> block(256 * 2);
  auto run = [&](int blocks) {
    for (int i = 0; i < blocks; ++i) {
      ASSERT_EQ(source.read(block.data(), 256, 2), 256);
      for (int f = 0; f < 256; ++f) {
        EXPECT_EQ(block[f * 2], block[f * 2 + 1]);
        mono.push_back(block[f * 2]);
      }
    }
  };
  run(375); // two seconds
  // A locate, 200 ms early.
  source.follow(96000, start + 1000.0, 1.0, true);
  run(375);
  // Stopped: nothing.
  source.follow(192000, start + 1050.0, 1.0, false);
  run(10);
  for (size_t i = mono.size() - 2560; i < mono.size(); ++i)
    ASSERT_EQ(mono[i], 0.0f);

  const auto frames = decode(mono);
  ASSERT_GE(frames.size(), 95u);
  EXPECT_EQ(frames.front().timecode.toString(), "01:00:00:00");
  EXPECT_NEAR(frames.front().startSample, 0.0, 0.3);
  bool jumped = false;
  for (const auto &f : frames) {
    if (frameNumber(f) >= start + 1000.0) {
      jumped = true;
      // The locate lands on the sample it was given.
      const double k = frameNumber(f) - (start + 1000.0);
      EXPECT_NEAR(f.startSample, 96000.0 + k * 1920.0, 0.3);
    }
  }
  EXPECT_TRUE(jumped);
}

// PHANTOM_LTC_DUMP=<file.wav>: two seconds of 00:10:00:00 at 30 fps, to read
// with another program.
TEST(PhLtcTest, DISABLED_DumpForAnotherReader) {
  const char *path = std::getenv("PHANTOM_LTC_DUMP");
  if (!path)
    GTEST_SKIP();
  const auto samples =
      encode(PhFrameRate::Fps_30, false,
             PhTimecode(0, 10, 0, 0).toFrameNumber(), 1.0, 96000);
  std::ofstream file(path, std::ios::binary);
  auto u32 = [&](uint32_t v) { file.write(reinterpret_cast<char *>(&v), 4); };
  auto u16 = [&](uint16_t v) { file.write(reinterpret_cast<char *>(&v), 2); };
  file.write("RIFF", 4);
  u32(36 + 96000 * 2);
  file.write("WAVEfmt ", 8);
  u32(16), u16(1), u16(1), u32(48000), u32(96000), u16(2), u16(16);
  file.write("data", 4);
  u32(96000 * 2);
  for (const float s : samples)
    u16(static_cast<uint16_t>(static_cast<int16_t>(std::lround(s * 32767))));
}
