#include <ai/PhAiTypes.hpp>
#include <audio/PhSpeechSegmenter.hpp>
#include <audio/PhVoiceDetector.hpp>
#include "PhSileroDetectorNode.hpp"
#include "PhWhisperModelResource.hpp"
#include "PhWhisperRuntime.hpp"
#include "PhWhisperTranscriberNode.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>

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

// The Silero Detector node hands a Voice Activity node a detector, or says why
// it cannot.
TEST(PhSileroDetectorNode, OffersTheModelsAndSaysWhatIsMissing) {
  PhSileroDetectorNode node;
  EXPECT_EQ(node.modelChoices().rfind("\tDefault", 0), 0u);
  const uint64_t before = node.version();
  node.setThreshold(0.7f);
  EXPECT_EQ(node.version(), before); // the segmenter's, not the detector's
  if (const char *vad = std::getenv("PHANTOM_WHISPER_VAD_MODEL"); vad && *vad)
    GTEST_SKIP() << "PHANTOM_WHISPER_VAD_MODEL is the default here";
  std::string error;
  EXPECT_FALSE(node.createDetector(error));
  EXPECT_NE(error.find("No Silero model"), std::string::npos) << error;
}

// The Whisper Transcriber node hands a Speech to Text node what it is set to.
TEST(PhWhisperTranscriberNode, OffersTheModelsAndTranscribes) {
  PhWhisperTranscriberNode node;
  EXPECT_EQ(node.modelChoices().rfind("\tDefault", 0), 0u);
  node.setLanguage("ja");
  auto ears = node.transcriber();
  ASSERT_NE(ears, nullptr);
  EXPECT_EQ(ears->transcribe({}, 16000).errorMessage, "nothing was recorded");
}

TEST(PhWhisperRuntime, SaysWhyWithoutAModelOrARecording) {
  PhWhisperRuntime whisper;
  PhWhisperTranscription request;
  EXPECT_EQ(whisper.transcribe({}, 16000, request).errorMessage,
            "nothing was recorded");
  const std::vector<float> silence(16000, 0.0f);
  request.model = "/no/such/ggml-model.bin";
  const PhAiResponse response = whisper.transcribe(silence, 16000, request);
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("not found"), std::string::npos)
      << response.errorMessage;
}

// Real transcription. Set PHANTOM_WHISPER_MODEL to a ggml model
// (ggml-tiny.en.bin is enough) and PHANTOM_WHISPER_SAMPLE to whisper.cpp's
// samples/jfk.wav. Sent at 48 kHz so the resampling is part of what is tested.
TEST(PhWhisperRuntime, TranscribesSpeech) {
  const char *model = std::getenv("PHANTOM_WHISPER_MODEL");
  const char *sample = std::getenv("PHANTOM_WHISPER_SAMPLE");
  if (!model || !*model || !sample || !*sample)
    GTEST_SKIP() << "PHANTOM_WHISPER_MODEL / PHANTOM_WHISPER_SAMPLE not set";

  std::vector<float> samples;
  int rate = 0;
  ASSERT_TRUE(readWav(sample, samples, rate)) << sample;
  // Up to 48 kHz first: a microphone's rate, which whisper.cpp needs brought
  // down.
  std::vector<float> up(samples.size() * 3);
  for (size_t i = 0; i < up.size(); ++i)
    up[i] = samples[std::min(i / 3, samples.size() - 1)];

  PhWhisperRuntime whisper;
  PhWhisperTranscription request;
  request.model = model;
  request.language = "en";
  const PhAiResponse response = whisper.transcribe(up, rate * 3, request);
  ASSERT_TRUE(response.ok) << response.errorMessage;
  const std::string heard = lower(response.message.content);
  EXPECT_NE(heard.find("ask not what your country can do for you"),
            std::string::npos)
      << response.message.content;
}

// Listening only as far as the recording goes (fitContext) hears it as well.
TEST(PhWhisperRuntime, TranscribesSpeechInItsOwnLength) {
  const char *model = std::getenv("PHANTOM_WHISPER_MODEL");
  const char *sample = std::getenv("PHANTOM_WHISPER_SAMPLE");
  if (!model || !*model || !sample || !*sample)
    GTEST_SKIP() << "PHANTOM_WHISPER_MODEL / PHANTOM_WHISPER_SAMPLE not set";

  std::vector<float> samples;
  int rate = 0;
  ASSERT_TRUE(readWav(sample, samples, rate)) << sample;
  PhWhisperRuntime whisper;
  PhWhisperTranscription request;
  request.model = model;
  request.language = "en";
  request.fitContext = true;
  const PhAiResponse response = whisper.transcribe(samples, rate, request);
  ASSERT_TRUE(response.ok) << response.errorMessage;
  EXPECT_NE(lower(response.message.content)
                .find("ask not what your country can do for you"),
            std::string::npos)
      << response.message.content;
}

// Silero cuts the speech out of a recording padded with silence. Set
// PHANTOM_WHISPER_VAD_MODEL to ggml-silero-v5.1.2.bin and
// PHANTOM_WHISPER_SAMPLE as above.
TEST(PhWhisperRuntime, SileroFindsTheSpeech) {
  const char *vad = std::getenv("PHANTOM_WHISPER_VAD_MODEL");
  const char *sample = std::getenv("PHANTOM_WHISPER_SAMPLE");
  if (!vad || !*vad || !sample || !*sample)
    GTEST_SKIP()
        << "PHANTOM_WHISPER_VAD_MODEL / PHANTOM_WHISPER_SAMPLE not set";

  PhWhisperRuntime whisper;
  // Named by its path, as a node's model is (or by an asset's id).
  std::string error;
  auto detector = whisper.createVoiceDetector(vad, error);
  ASSERT_TRUE(detector) << error;
  EXPECT_EQ(detector->sampleRate(), 16000);

  std::vector<float> speech;
  int rate = 0;
  ASSERT_TRUE(readWav(sample, speech, rate)) << sample;
  std::vector<float> audio(rate, 0.0f); // a second before
  audio.insert(audio.end(), speech.begin(), speech.end());
  audio.insert(audio.end(), size_t(rate * 1.5), 0.0f); // and after

  PhSpeechSegmenter segmenter(std::move(detector));
  std::vector<PhSpeechSegmenter::Utterance> heard;
  const size_t block = rate / 100;
  for (size_t at = 0; at < audio.size(); at += block)
    for (auto &u : segmenter.push(audio.data() + at,
                                  std::min(block, audio.size() - at), rate))
      heard.push_back(std::move(u));
  ASSERT_FALSE(heard.empty());
  EXPECT_FALSE(segmenter.speaking());
  double total = 0;
  for (const auto &u : heard)
    total += double(u.samples.size()) / u.sampleRate;
  // The speech, and none of the silence around it.
  EXPECT_GT(total, 0.6 * speech.size() / rate);
  EXPECT_LT(total, double(speech.size()) / rate + 1.0);
}

// Both kinds come as .bin; the file says which it is, so a Silero file given
// to Speech to Text is refused with the reason, and a Whisper model is no
// voice detector.
TEST(PhWhisperRuntime, TellsAWhisperModelFromASileroOne) {
  const char *model = std::getenv("PHANTOM_WHISPER_MODEL");
  const char *vad = std::getenv("PHANTOM_WHISPER_VAD_MODEL");
  if (!model || !*model || !vad || !*vad)
    GTEST_SKIP() << "PHANTOM_WHISPER_MODEL / PHANTOM_WHISPER_VAD_MODEL not set";
  EXPECT_EQ(phWhisperFileKind(model), PhWhisperFileKind::Whisper);
  EXPECT_EQ(phWhisperFileKind(vad), PhWhisperFileKind::VoiceDetector);
  EXPECT_EQ(phWhisperFileKind("/no/such/file.bin"), PhWhisperFileKind::Missing);

  PhWhisperModelResource resource;
  resource.loadSource(vad);
  EXPECT_TRUE(resource.isVoiceDetector());
  EXPECT_GT(resource.fileBytes(), 0u);
  resource.loadSource(model);
  EXPECT_FALSE(resource.isVoiceDetector());

  PhWhisperRuntime whisper;
  std::string error;
  EXPECT_FALSE(whisper.createVoiceDetector(model, error));
  EXPECT_NE(error.find("not a voice detector"), std::string::npos) << error;
  const std::vector<float> silence(16000, 0.0f);
  PhWhisperTranscription request;
  request.model = vad;
  const PhAiResponse response = whisper.transcribe(silence, 16000, request);
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("voice detector"), std::string::npos)
      << response.errorMessage;
}

// openai/whisper-base on Hugging Face is the Transformers download: its
// pytorch_model.bin is a zip that whisper.cpp only calls "bad magic". It is
// told apart, kept out of the model lists, and refused with where to look.
TEST(PhWhisperRuntime, SaysWhereToGetAModelForTheWrongDownload) {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "ph-whisper-wrong-download";
  std::filesystem::create_directories(dir);
  const std::string pytorch = (dir / "pytorch_model.bin").string();
  std::ofstream(pytorch, std::ios::binary) << "PK\x03\x04"
                                              "archive/data.pkl";
  const std::string other = (dir / "weights.bin").string();
  std::ofstream(other, std::ios::binary) << "something else entirely";
  EXPECT_EQ(phWhisperFileKind(pytorch), PhWhisperFileKind::PyTorch);
  EXPECT_EQ(phWhisperFileKind(other), PhWhisperFileKind::Unknown);

  PhWhisperModelResource resource;
  resource.loadSource(pytorch);
  EXPECT_NE(resource.kind().find("PyTorch"), std::string::npos);

  PhWhisperRuntime whisper;
  const std::vector<float> silence(16000, 0.0f);
  PhWhisperTranscription request;
  request.model = pytorch;
  PhAiResponse response = whisper.transcribe(silence, 16000, request);
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("ggerganov/whisper.cpp"),
            std::string::npos)
      << response.errorMessage;
  request.model = other;
  response = whisper.transcribe(silence, 16000, request);
  EXPECT_NE(response.errorMessage.find("not a whisper.cpp"), std::string::npos)
      << response.errorMessage;
  std::string error;
  EXPECT_FALSE(whisper.createVoiceDetector(pytorch, error));
  EXPECT_NE(error.find("ggerganov/whisper.cpp"), std::string::npos) << error;
  std::filesystem::remove_all(dir);
}
