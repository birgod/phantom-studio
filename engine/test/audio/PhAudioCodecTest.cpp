#include "audio/PhAudioClip.hpp"
#include "audio/PhPcm16Decoder.hpp"
#include "codec/PhCodecs.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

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

bool decode(const std::string &bytes, PhAudioDecodeResult &audio,
            std::string *why = nullptr) {
  return PhDecodeAudio(reinterpret_cast<const uint8_t *>(bytes.data()),
                       bytes.size(), audio, {}, why);
}

std::string encodeWav(const std::vector<float> &samples, int channels,
                      int rate) {
  PhByteArray bytes;
  EXPECT_TRUE(
      PhEncodeAudio({samples.data(), samples.size() / channels, channels, rate},
                    "wav", bytes));
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

std::filesystem::path writeFile(const std::string &name,
                                const std::string &bytes) {
  const auto path = std::filesystem::path(testing::TempDir()) / name;
  std::ofstream(path, std::ios::binary) << bytes;
  return path;
}
} // namespace

TEST(PhWavCodec, ReadsBackWhatItWrote) {
  const std::vector<float> samples = {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 0.25f};
  PhAudioDecodeResult audio;
  ASSERT_TRUE(decode(encodeWav(samples, 2, 22050), audio));
  EXPECT_EQ(audio.channels, 2);
  EXPECT_EQ(audio.sampleRate, 22050);
  EXPECT_EQ(audio.frameCount(), 3u);
  ASSERT_EQ(audio.samples.size(), samples.size());
  for (size_t i = 0; i < samples.size(); ++i)
    EXPECT_NEAR(audio.samples[i], samples[i], 1.0f / 32767.0f);
}

TEST(PhWavCodec, WritesA16BitPcmFile) {
  const std::string wav = encodeWav({0.0f, 1.0f, -1.0f, 2.0f}, 2, 8000);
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

TEST(PhWavCodec, ReadsTwentyFourBitAndFloat) {
  std::string data24;
  put(data24, 0x400000, 3); // +0.5
  put(data24, 0xC00000, 3); // -0.5
  PhAudioDecodeResult audio;
  ASSERT_TRUE(decode(wav(1, 24, 1, 48000, data24), audio));
  ASSERT_EQ(audio.samples.size(), 2u);
  EXPECT_FLOAT_EQ(audio.samples[0], 0.5f);
  EXPECT_FLOAT_EQ(audio.samples[1], -0.5f);

  std::string data32(8, '\0');
  const float values[] = {0.75f, -0.125f};
  std::memcpy(data32.data(), values, 8);
  ASSERT_TRUE(decode(wav(3, 32, 1, 24000, data32), audio));
  ASSERT_EQ(audio.samples.size(), 2u);
  EXPECT_FLOAT_EQ(audio.samples[0], 0.75f);
  EXPECT_FLOAT_EQ(audio.samples[1], -0.125f);
  EXPECT_EQ(audio.sampleRate, 24000);
}

TEST(PhWavCodec, SaysWhatItCannotRead) {
  PhAudioDecodeResult audio;
  std::string why;
  EXPECT_FALSE(decode("{\"detail\": \"oops\"}", audio, &why));
  EXPECT_EQ(why, "no audio codec reads this format");
  EXPECT_FALSE(decode(wav(2, 4, 1, 8000, "ab"), audio, &why)); // ADPCM
  EXPECT_EQ(why, "WAV sample format is not PCM or float");
}

// The bytes decide when there are bytes; the extension only when there are
// none (choosing before the file is read).
TEST(PhWavCodec, IsFoundByItsBytesOrItsExtension) {
  const std::string bytes = encodeWav({0.0f}, 1, 8000);
  const auto *data = reinterpret_cast<const uint8_t *>(bytes.data());
  EXPECT_NE(PhAudioCodecFor(data, bytes.size()), nullptr);
  EXPECT_NE(PhAudioCodecFor(nullptr, 0, ".WAV"), nullptr);
  EXPECT_EQ(PhAudioCodecFor(nullptr, 0, "mp3"), nullptr);
  const std::string json = "{\"detail\": \"oops\"}";
  EXPECT_EQ(PhAudioCodecFor(reinterpret_cast<const uint8_t *>(json.data()),
                            json.size(), "wav"),
            nullptr);
  const auto extensions = PhCodecExtensions("AudioCodecInterface");
  EXPECT_NE(std::ranges::find(extensions, "wav"), extensions.end());
}

// A WAV at the mixer's rate arrives sample for sample, at its own width.
TEST(PhWavCodec, AClipReadsTheFileExactly) {
  std::vector<float> samples(960);
  for (size_t i = 0; i < samples.size(); ++i)
    samples[i] = static_cast<float>(i % 100) / 100.0f - 0.5f;
  PhAudioClipResource clip;
  clip.loadSource(
      writeFile("exact.wav", encodeWav(samples, 1, 48000)).string());
  clip.load();
  ASSERT_TRUE(clip.getClip()->isValid());
  EXPECT_EQ(clip.channels(), 1);
  EXPECT_EQ(clip.sampleRate(), 48000);
  ASSERT_EQ(clip.frameCount(), 960);
  const auto &pcm = *clip.getClip()->samples();
  for (size_t i = 0; i < samples.size(); ++i)
    EXPECT_NEAR(pcm[i], samples[i], 1.0f / 32767.0f);
}

// The voice does not convert rates, so the clip is brought to the mixer's.
TEST(PhWavCodec, AClipIsBroughtToTheMixersRate) {
  PhAudioClipResource clip;
  clip.loadSource(
      writeFile("half.wav",
                encodeWav(std::vector<float>(4800, 0.25f), 2, 24000))
          .string());
  clip.load();
  ASSERT_TRUE(clip.getClip()->isValid());
  EXPECT_EQ(clip.channels(), 2);
  EXPECT_EQ(clip.sampleRate(), 48000);
  EXPECT_EQ(clip.frameCount(), 4800);
  EXPECT_NEAR((*clip.getClip()->samples())[2400], 0.25f, 1e-3f);
}

// A stream cut mid-sample: the odd byte waits for its other half.
TEST(PhPcm16Decoder, PiecesNeedNotEndOnASample) {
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
