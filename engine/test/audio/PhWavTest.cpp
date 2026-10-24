#include "PhWav.hpp"
#include <cstdint>
#include <cstring>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {
void put(std::string &out, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i)
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
}

// A WAV file by hand: `format` 1 (PCM) or 3 (float), with a chunk the reader
// has to step over before the data.
std::string wav(int format, int bits, int channels, int rate,
                const std::string &data) {
  std::string fmt;
  put(fmt, format, 2);
  put(fmt, channels, 2);
  put(fmt, rate, 4);
  put(fmt, rate * channels * bits / 8, 4);
  put(fmt, channels * bits / 8, 2);
  put(fmt, bits, 2);
  std::string out = "RIFF";
  put(out, 4 + 8 + fmt.size() + 8 + 3 + 1 + 8 + data.size(), 4);
  out += "WAVEfmt ";
  put(out, fmt.size(), 4);
  out += fmt;
  out += "LIST";
  put(out, 3, 4);
  out += "abc";
  out.push_back('\0'); // odd chunks are padded
  out += "data";
  put(out, data.size(), 4);
  out += data;
  return out;
}
} // namespace

TEST(PhWav, ReadsBackWhatItWrote) {
  const std::vector<float> samples = {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 0.25f};
  const std::string bytes = phEncodeWav(samples.data(), 3, 2, 22050);
  PhWavAudio audio;
  ASSERT_TRUE(phDecodeWav(bytes, audio));
  EXPECT_EQ(audio.channels, 2);
  EXPECT_EQ(audio.sampleRate, 22050);
  ASSERT_EQ(audio.samples.size(), samples.size());
  for (size_t i = 0; i < samples.size(); ++i)
    EXPECT_NEAR(audio.samples[i], samples[i], 1.0f / 32767.0f);
}

TEST(PhWav, ReadsTwentyFourBitAndFloat) {
  std::string data24;
  put(data24, 0x400000, 3); // +0.5
  put(data24, 0xC00000, 3); // -0.5
  PhWavAudio audio;
  ASSERT_TRUE(phDecodeWav(wav(1, 24, 1, 48000, data24), audio));
  ASSERT_EQ(audio.samples.size(), 2u);
  EXPECT_FLOAT_EQ(audio.samples[0], 0.5f);
  EXPECT_FLOAT_EQ(audio.samples[1], -0.5f);

  std::string data32(8, '\0');
  const float values[] = {0.75f, -0.125f};
  std::memcpy(data32.data(), values, 8);
  ASSERT_TRUE(phDecodeWav(wav(3, 32, 1, 24000, data32), audio));
  ASSERT_EQ(audio.samples.size(), 2u);
  EXPECT_FLOAT_EQ(audio.samples[0], 0.75f);
  EXPECT_FLOAT_EQ(audio.samples[1], -0.125f);
  EXPECT_EQ(audio.sampleRate, 24000);
}

TEST(PhWav, SaysWhatItCannotRead) {
  PhWavAudio audio;
  std::string why;
  EXPECT_FALSE(phDecodeWav("{\"detail\": \"oops\"}", audio, &why));
  EXPECT_EQ(why, "not a WAV file");
  EXPECT_FALSE(phDecodeWav(wav(2, 4, 1, 8000, "ab"), audio, &why)); // ADPCM
  EXPECT_EQ(why, "WAV sample format is not PCM or float");
}

// A stream cut mid-sample: the odd byte waits for its other half.
TEST(PhWav, Pcm16PiecesNeedNotEndOnASample) {
  const int16_t values[] = {16384, -16384, 32767};
  const char *bytes = reinterpret_cast<const char *>(values);
  PhPcm16Decoder decoder;
  std::vector<float> out;
  decoder.push(bytes, 1, out); // half a sample
  EXPECT_TRUE(out.empty());
  decoder.push(bytes + 1, 4, out);
  decoder.push(bytes + 5, 1, out);
  ASSERT_EQ(out.size(), 3u);
  EXPECT_FLOAT_EQ(out[0], 0.5f);
  EXPECT_FLOAT_EQ(out[1], -0.5f);
  EXPECT_NEAR(out[2], 1.0f, 1e-4f);
}
