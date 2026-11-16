#include "audio/PhSpeechSegmenter.hpp"

#include "audio/PhVoiceDetector.hpp"

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace {
constexpr int kRate = 48000;

// A room: a little hiss, and a voice (a tone) where it says so.
class Room {
public:
  std::vector<float> quiet(double seconds) { return make(seconds, 0.0); }
  std::vector<float> voice(double seconds) { return make(seconds, 0.3); }

private:
  std::mt19937 _random{7};
  size_t _t = 0;
  std::vector<float> make(double seconds, double level) {
    std::normal_distribution<float> hiss(0.0f, 0.002f);
    std::vector<float> out(size_t(seconds * kRate));
    for (auto &s : out) {
      s = hiss(_random) +
          float(level * std::sin(2 * std::numbers::pi * 220 * _t / kRate));
      ++_t;
    }
    return out;
  }
};

// Fed 10 ms at a time, as a microphone node would.
std::vector<PhSpeechSegmenter::Utterance>
feed(PhSpeechSegmenter &segmenter, const std::vector<float> &audio) {
  std::vector<PhSpeechSegmenter::Utterance> out;
  for (size_t at = 0; at < audio.size(); at += 480)
    for (auto &u :
         segmenter.push(audio.data() + at,
                        std::min<size_t>(480, audio.size() - at), kRate))
      out.push_back(std::move(u));
  return out;
}

double seconds(const PhSpeechSegmenter::Utterance &u) {
  return double(u.samples.size()) / u.sampleRate;
}
} // namespace

// What is between the voice starting and enough quiet after it is one
// utterance, and its beginning is kept: the pre-roll, then the voice, then a
// short tail -- not the rest of the quiet that ended it.
TEST(PhSpeechSegmenter, CutsAnUtteranceOutOfTheRoom) {
  PhSpeechSegmenter segmenter;
  PhSpeechSegmenterParams params;
  params.preRoll = 0.3;
  params.silence = 0.5;
  segmenter.setParams(params);
  Room room;
  EXPECT_TRUE(feed(segmenter, room.quiet(1.0)).empty());
  EXPECT_FALSE(segmenter.speaking());
  EXPECT_TRUE(feed(segmenter, room.voice(1.0)).empty());
  EXPECT_TRUE(segmenter.speaking());
  const auto heard = feed(segmenter, room.quiet(1.0));
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_FALSE(segmenter.speaking());
  EXPECT_EQ(heard[0].sampleRate, kRate);
  // 0.3 pre-roll + 1.0 voice + 0.2 tail.
  EXPECT_NEAR(seconds(heard[0]), 1.5, 0.05);
  // The voice starts where the pre-roll ends.
  const auto &s = heard[0].samples;
  double before = 0, after = 0;
  for (size_t i = 0; i < size_t(0.25 * kRate); ++i)
    before = std::max(before, double(std::abs(s[i])));
  for (size_t i = size_t(0.35 * kRate); i < size_t(0.45 * kRate); ++i)
    after = std::max(after, double(std::abs(s[i])));
  EXPECT_LT(before, 0.02);
  EXPECT_GT(after, 0.25);
}

// A pause shorter than `silence` keeps two phrases one; a click shorter than
// `minSpeech` is nothing.
TEST(PhSpeechSegmenter, KeepsAPauseAndDropsAClick) {
  PhSpeechSegmenter segmenter;
  PhSpeechSegmenterParams params;
  params.silence = 0.6;
  params.minSpeech = 0.25;
  segmenter.setParams(params);
  Room room;
  feed(segmenter, room.quiet(0.5));
  feed(segmenter, room.voice(0.08)); // a click
  EXPECT_TRUE(feed(segmenter, room.quiet(1.0)).empty());

  feed(segmenter, room.voice(0.5));
  feed(segmenter, room.quiet(0.3)); // a breath
  feed(segmenter, room.voice(0.5));
  const auto heard = feed(segmenter, room.quiet(1.0));
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_NEAR(seconds(heard[0]), 0.3 + 1.3 + 0.2, 0.06);
}

// Talking past `maxSeconds` is cut there and goes on as the next; what is
// still being said when the stream stops comes out of flush().
TEST(PhSpeechSegmenter, CutsALongSpeechAndFlushesTheRest) {
  PhSpeechSegmenter segmenter;
  PhSpeechSegmenterParams params;
  params.maxSeconds = 2.0;
  params.preRoll = 0.0;
  segmenter.setParams(params);
  Room room;
  feed(segmenter, room.quiet(0.5));
  const auto cut = feed(segmenter, room.voice(3.0));
  ASSERT_EQ(cut.size(), 1u);
  EXPECT_NEAR(seconds(cut[0]), 2.0, 0.03);
  const auto rest = segmenter.flush();
  ASSERT_TRUE(rest.has_value());
  EXPECT_NEAR(seconds(*rest), 1.0, 0.05);
  EXPECT_FALSE(segmenter.flush().has_value());
}

// The energy detector follows the room: a steady fan is not speech, a voice
// over it is.
TEST(PhVoiceDetector, TheEnergyDetectorHearsAboveTheRoom) {
  auto detector = phCreateEnergyVoiceDetector();
  ASSERT_EQ(detector->sampleRate(), 16000);
  const size_t frame = detector->frameSize();
  std::mt19937 random(3);
  std::normal_distribution<float> fan(0.0f, 0.05f);
  std::vector<float> audio(frame * 100);
  for (auto &s : audio)
    s = fan(random);
  std::vector<float> p;
  detector->process(audio.data(), 100, p);
  ASSERT_EQ(p.size(), 100u);
  for (size_t i = 10; i < p.size(); ++i)
    EXPECT_LT(p[i], 0.5f) << i;

  audio.resize(frame * 50); // a second: the floor does not rise to the voice
  for (size_t i = 0; i < audio.size(); ++i)
    audio[i] =
        fan(random) + 0.5f * std::sin(2 * std::numbers::pi * 300 * i / 16000.0);
  p.clear();
  detector->process(audio.data(), 50, p);
  for (size_t i = 0; i < p.size(); ++i)
    EXPECT_GT(p[i], 0.5f) << i;
}
