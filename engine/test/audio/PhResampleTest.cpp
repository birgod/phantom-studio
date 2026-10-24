#include "PhResample.hpp"
#include "PhWav.hpp"
#include <cmath>
#include <cstring>
#include <gtest/gtest.h>
#include <numbers>
#include <vector>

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

TEST(PhWav, WritesA16BitPcmFile) {
  const float samples[] = {0.0f, 1.0f, -1.0f, 2.0f};
  const std::string wav = phEncodeWav(samples, 2, 2, 8000);
  ASSERT_EQ(wav.size(), 44u + 8u);
  EXPECT_EQ(wav.substr(0, 4), "RIFF");
  EXPECT_EQ(wav.substr(8, 8), "WAVEfmt ");
  int16_t data[4];
  std::memcpy(data, wav.data() + 44, sizeof(data));
  EXPECT_EQ(data[0], 0);
  EXPECT_EQ(data[1], 32767);
  EXPECT_EQ(data[2], -32767);
  EXPECT_EQ(data[3], 32767); // clipped
  uint32_t rate;
  std::memcpy(&rate, wav.data() + 24, sizeof(rate));
  EXPECT_EQ(rate, 8000u);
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
