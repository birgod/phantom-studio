#include "PhWhisperProvider.hpp"
#include <PhAiTypes.hpp>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <vector>

namespace {
// The 16-bit PCM of a plain WAV, mixed to mono (whisper.cpp's samples/jfk.wav).
bool readWav(const std::string &path, std::vector<float> &samples, int &rate) {
  std::ifstream in(path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
  if (bytes.size() < 44 || bytes.compare(0, 4, "RIFF") != 0)
    return false;
  uint16_t channels = 0, bits = 0;
  uint32_t sampleRate = 0;
  size_t at = 12;
  while (at + 8 <= bytes.size()) {
    uint32_t size;
    std::memcpy(&size, bytes.data() + at + 4, 4);
    const std::string id = bytes.substr(at, 4);
    if (id == "fmt ") {
      std::memcpy(&channels, bytes.data() + at + 10, 2);
      std::memcpy(&sampleRate, bytes.data() + at + 12, 4);
      std::memcpy(&bits, bytes.data() + at + 22, 2);
    } else if (id == "data" && bits == 16 && channels > 0) {
      const size_t frames =
          std::min<size_t>(size, bytes.size() - at - 8) / (2 * channels);
      samples.resize(frames);
      for (size_t f = 0; f < frames; ++f) {
        float mixed = 0;
        for (uint16_t c = 0; c < channels; ++c) {
          int16_t v;
          std::memcpy(&v, bytes.data() + at + 8 + 2 * (f * channels + c), 2);
          mixed += v / 32768.0f;
        }
        samples[f] = mixed / channels;
      }
      rate = static_cast<int>(sampleRate);
      return true;
    }
    at += 8 + size + (size & 1);
  }
  return false;
}

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return text;
}
} // namespace

TEST(PhWhisperProvider, ListensButDoesNotConverse) {
  PhWhisperProvider provider;
  EXPECT_EQ(provider.name(), "whisper");
  EXPECT_FALSE(provider.can(PhAiNeed::Chat));
  EXPECT_FALSE(provider.can(PhAiNeed::Tools));
  EXPECT_TRUE(provider.can(PhAiNeed::Transcription));
  EXPECT_FALSE(provider.complete(PhAiRequest{}).ok);
}

TEST(PhWhisperProvider, SaysWhyWithoutAModelOrARecording) {
  PhWhisperProvider provider;
  PhAiTranscriptionRequest request;
  EXPECT_EQ(provider.transcribe(request).errorMessage, "nothing was recorded");
  request.samples.assign(16000, 0.0f);
  request.sampleRate = 16000;
  request.model = "/no/such/ggml-model.bin";
  const PhAiResponse response = provider.transcribe(request);
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("not found"), std::string::npos)
      << response.errorMessage;
}

// Real transcription. Set PHANTOM_WHISPER_MODEL to a ggml model
// (ggml-tiny.en.bin is enough) and PHANTOM_WHISPER_SAMPLE to whisper.cpp's
// samples/jfk.wav. Sent at 48 kHz so the resampling is part of what is tested.
TEST(PhWhisperProvider, TranscribesSpeech) {
  const char *model = std::getenv("PHANTOM_WHISPER_MODEL");
  const char *sample = std::getenv("PHANTOM_WHISPER_SAMPLE");
  if (!model || !*model || !sample || !*sample)
    GTEST_SKIP() << "PHANTOM_WHISPER_MODEL / PHANTOM_WHISPER_SAMPLE not set";

  std::vector<float> samples;
  int rate = 0;
  ASSERT_TRUE(readWav(sample, samples, rate)) << sample;
  // Up to 48 kHz first: a microphone's rate, which the provider brings down.
  std::vector<float> up(samples.size() * 3);
  for (size_t i = 0; i < up.size(); ++i)
    up[i] = samples[std::min(i / 3, samples.size() - 1)];

  PhWhisperProvider provider;
  PhAiTranscriptionRequest request;
  request.model = model;
  request.samples = std::move(up);
  request.sampleRate = rate * 3;
  request.language = "en";
  const PhAiResponse response = provider.transcribe(request);
  ASSERT_TRUE(response.ok) << response.errorMessage;
  const std::string heard = lower(response.message.content);
  EXPECT_NE(heard.find("ask not what your country can do for you"),
            std::string::npos)
      << response.message.content;
}
