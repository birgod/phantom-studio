#include "audio/PhResample.hpp"

#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {
std::vector<float> tone(double hz, int rate, double seconds) {
  std::vector<float> out(static_cast<size_t>(rate * seconds));
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<float>(0.5 *
                                std::sin(2 * std::numbers::pi * hz * i / rate));
  return out;
}

// Away from the ends, where the kernel has fewer taps.
double rms(const std::vector<float> &x) {
  double sum = 0;
  const size_t margin = x.size() / 10;
  for (size_t i = margin; i < x.size() - margin; ++i)
    sum += double(x[i]) * x[i];
  return std::sqrt(sum / (x.size() - 2 * margin));
}
} // namespace

// What a speech model hears survives going down to 16 kHz; what lies above
// its band does not fold back into it.
TEST(PhResample, KeepsTheBandAndDropsWhatIsAboveIt) {
  const auto speech = tone(1000, 48000, 1.0);
  const auto down = phResampleMono(speech.data(), speech.size(), 48000, 16000);
  EXPECT_EQ(down.size(), 16000u);
  EXPECT_NEAR(rms(down), 0.5 / std::sqrt(2.0), 0.01);
  // The sine is where it should be: half a second in, plus a quarter period
  // of 1 kHz (16 samples at 16 kHz), is its crest.
  ASSERT_GT(down.size(), 8004u);
  EXPECT_NEAR(down[8000 + 4], 0.5, 0.02);

  const auto hiss = tone(12000, 48000, 1.0); // folds to 4 kHz if aliased
  const auto gone = phResampleMono(hiss.data(), hiss.size(), 48000, 16000);
  EXPECT_LT(rms(gone), 0.01);
}

TEST(PhResample, GoesUpAndKeepsTheSameRateAsItIs) {
  const auto source = tone(440, 16000, 0.5);
  const auto up = phResampleMono(source.data(), source.size(), 16000, 44100);
  EXPECT_EQ(up.size(), 22050u);
  EXPECT_NEAR(rms(up), 0.5 / std::sqrt(2.0), 0.01);
  const auto same = phResampleMono(source.data(), source.size(), 16000, 16000);
  EXPECT_EQ(same, source);
  EXPECT_TRUE(phResampleMono(nullptr, 0, 48000, 16000).empty());
}

// Block by block it is the same filter as all at once: the samples agree
// wherever the whole-recording one had its full kernel too.
TEST(PhStreamResampler, AgreesWithTheWholeRecording) {
  const auto speech = tone(700, 48000, 0.5);
  const auto whole = phResampleMono(speech.data(), speech.size(), 48000, 16000);
  PhStreamResampler stream(48000, 16000);
  std::vector<float> streamed;
  for (size_t at = 0; at < speech.size(); at += 441) // 10 ms blocks, uneven
    stream.push(speech.data() + at, std::min<size_t>(441, speech.size() - at),
                streamed);
  // Only the last half kernel is still waiting.
  ASSERT_GT(streamed.size(), whole.size() - 20);
  for (size_t i = 100; i < streamed.size(); ++i)
    ASSERT_NEAR(streamed[i], whole[i], 1e-4) << i;
}

// A ratio of many phases (44.1 kHz to 48 kHz has 160 of them) keeps its level
// both ways, and streams the same as all at once.
TEST(PhStreamResampler, AgreesAcrossARatioOfManyPhases) {
  for (const auto &[from, to] : {std::pair{44100, 48000}, {48000, 44100}}) {
    const auto source = tone(1000, from, 0.5);
    const auto whole = phResampleMono(source.data(), source.size(), from, to);
    EXPECT_EQ(whole.size(), source.size() * to / from);
    EXPECT_NEAR(rms(whole), 0.5 / std::sqrt(2.0), 0.01);
    PhStreamResampler stream(from, to);
    std::vector<float> streamed;
    for (size_t at = 0; at < source.size(); at += 480)
      stream.push(source.data() + at, std::min<size_t>(480, source.size() - at),
                  streamed);
    ASSERT_GT(streamed.size(), whole.size() - 20);
    for (size_t i = 100; i < streamed.size(); ++i)
      ASSERT_NEAR(streamed[i], whole[i], 1e-4) << from << " " << i;
  }
}

// What a stream encoder is handed: stereo at its rate, whatever the bus has.
// A mono bus goes to both sides; a wider one gives its first two channels.
TEST(PhStereoResampler, MakesStereoAtItsRateFromAnyBus) {
  PhStereoResampler stereo(48000);
  std::vector<float> out;
  // 48 kHz, three channels: no filtering, channels 0 and 1 straight through.
  const std::vector<float> wide = {0.1f, 0.2f, 0.9f, 0.3f, 0.4f, 0.9f};
  EXPECT_EQ(stereo.push(wide.data(), 2, 3, 48000, out), 2u);
  EXPECT_EQ(out, (std::vector<float>{0.1f, 0.2f, 0.3f, 0.4f}));
  // Mono at 44.1 kHz: the same sound on both sides, at 48 kHz, keeping its
  // level.
  const auto mono = tone(1000, 44100, 0.5);
  std::vector<float> left, right;
  for (size_t at = 0; at < mono.size(); at += 441) {
    stereo.push(mono.data() + at,
                static_cast<int>(std::min<size_t>(441, mono.size() - at)), 1,
                44100, out);
    for (size_t f = 0; f < out.size() / 2; ++f) {
      left.push_back(out[f * 2]);
      right.push_back(out[f * 2 + 1]);
    }
  }
  EXPECT_EQ(left, right);
  EXPECT_NEAR(static_cast<double>(left.size()), 24000.0, 20.0);
  EXPECT_NEAR(rms(left), 0.5 / std::sqrt(2.0), 0.01);
  EXPECT_EQ(stereo.push(nullptr, 0, 2, 48000, out), 0u);
  EXPECT_TRUE(out.empty());
}