#include "PhVoicevoxCore.hpp"
#include "PhVoicevoxCoreProvider.hpp"
#include "PhVoicevoxModelResource.hpp"
#include "PhVoicevoxSettings.hpp"
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhResourceServer.hpp>
#include <PhSettingsServer.hpp>
#include <PhTextToSpeechNode.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <voicevox_core.h>

namespace fs = std::filesystem;

namespace {
// The settings, as the provider reads them: a server of its own, so what a
// test sets is not the person's.
class VoicevoxCore : public ::testing::Test {
protected:
  PhSettingsServer settingsServer;

  void SetUp() override {
    settingsServer.initialize();
    settingsServer.discoverSections();
  }
  void TearDown() override { settingsServer.finalize(); }

  PhVoicevoxSettings &settings() {
    return *PhSettingsServer::section<PhVoicevoxSettings>();
  }
};

PhResourceServer &resources() {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>()->initialize();
  }
  return *engine.getSubsystem<PhResourceServer>();
}
} // namespace

// The dictionary the plugin ships reads Japanese: what every voice starts
// from, and the one part of the core that needs nothing downloaded.
TEST(PhVoicevoxDictionary, ReadsJapanese) {
  OpenJtalkRc *openJtalk = nullptr;
  ASSERT_EQ(voicevox_open_jtalk_rc_new(PH_TEST_OPEN_JTALK_DIC, &openJtalk),
            VOICEVOX_RESULT_OK);
  char *json = nullptr;
  ASSERT_EQ(voicevox_open_jtalk_rc_analyze(openJtalk, "こんにちは", &json),
            VOICEVOX_RESULT_OK);
  const auto labels = nlohmann::json::parse(json, nullptr, false);
  voicevox_string_free(json);
  voicevox_open_jtalk_rc_delete(openJtalk);
  ASSERT_TRUE(labels.is_array());
  EXPECT_FALSE(labels.empty());
}

TEST(PhVoicevoxMessages, SayWhatWentWrong) {
  EXPECT_FALSE(phVoicevoxMessage(VOICEVOX_RESULT_RUN_MODEL_ERROR).empty());
  std::string error;
  EXPECT_TRUE(phVoicevoxModelVoices("/no/such/model.vvm", &error).empty());
  EXPECT_FALSE(error.empty());
}

// Something that is not a model says so where the asset is shown.
TEST(PhVoicevoxModelResource, SaysWhenAFileIsNoModel) {
  const fs::path path = fs::temp_directory_path() / "ph-not-a-model.vvm";
  std::ofstream(path) << "not a zip";
  PhVoicevoxModelResource model;
  ASSERT_TRUE(model.loadSource(path.string()));
  EXPECT_TRUE(model.voices().empty());
  EXPECT_EQ(model.voiceNames().rfind("cannot be read: ", 0), 0u)
      << model.voiceNames();
  fs::remove(path);
}

// The model is a .vvm asset the node references, shown even before the
// project has one; a file that is no model has no voices.
TEST_F(VoicevoxCore, ANodeChoosesItsModelAsAnAsset) {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto provider = std::make_shared<PhVoicevoxCoreProvider>();
  engine.getSubsystem<PhAiServer>()->registerProvider(provider);

  PhTextToSpeechNode tts;
  tts.setProvider("voicevox-core");
  EXPECT_EQ(tts.modelField(), "asset");
  EXPECT_EQ(tts.modelAssetChoices(), "\tDefault");

  const fs::path path = fs::temp_directory_path() / "ph-not-a-voice.vvm";
  std::ofstream(path) << "not a zip";
  auto model = std::static_pointer_cast<PhVoicevoxModelResource>(
      resources().createInternal("voicevox-model-asset", [] {
        return std::make_shared<PhVoicevoxModelResource>();
      }));
  ASSERT_TRUE(model && model->loadSource(path.string()));
  tts.setModelAsset(std::shared_ptr<PhAiModelResource>(model));
  EXPECT_TRUE(provider->speechVoices("voicevox-model-asset").empty());

  resources().destroy("voicevox-model-asset");
  engine.getSubsystem<PhAiServer>()->unregisterProvider("voicevox-core");
  fs::remove(path);
}

// No models: no voices, and speaking says to import one. Before a runtime is
// loaded (it is, once per process), it says that is missing too.
TEST_F(VoicevoxCore, WithoutAModelItSaysWhatIsMissing) {
  PhVoicevoxCoreProvider provider;
  provider.setDictionaryDirectory(PH_TEST_OPEN_JTALK_DIC);
  EXPECT_TRUE(provider.speechVoices("").empty());

  PhAiSpeechRequest request;
  request.text = "こんにちは";
  auto response = provider.synthesize(request, {});
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("import a .vvm"), std::string::npos)
      << response.errorMessage;

  request.voice = "3";
  if (!voicevox_onnxruntime_get()) {
    response = provider.synthesize(request, {});
    EXPECT_FALSE(response.ok);
    EXPECT_NE(response.errorMessage.find("ONNX Runtime"), std::string::npos)
        << response.errorMessage;
  }

  request.voice = "zundamon";
  EXPECT_NE(
      provider.synthesize(request, {}).errorMessage.find("not a VOICEVOX"),
      std::string::npos);
}

// The runtime the plugin ships loads: speaking gets past it to the model.
TEST_F(VoicevoxCore, TheShippedRuntimeLoads) {
  settings().onnxruntime = PH_TEST_VOICEVOX_ONNXRUNTIME;
  settings().acceleration = PhVoicevoxSettings::Acceleration::Cpu;
  PhVoicevoxCoreProvider provider;
  provider.setDictionaryDirectory(PH_TEST_OPEN_JTALK_DIC);
  PhAiSpeechRequest request;
  request.text = "こんにちは";
  request.voice = "3";
  const auto response = provider.synthesize(request, {});
  EXPECT_NE(voicevox_onnxruntime_get(), nullptr);
  EXPECT_NE(response.errorMessage.find("no VOICEVOX model"), std::string::npos)
      << response.errorMessage;
}

// The real thing, on the shipped runtime, when there are voice models:
// PHANTOM_VOICEVOX_DIR is VOICEVOX's downloader's voicevox_core folder, whose
// models/vvms has them. A model is named as a node names its asset. Each
// sentence arrives in pieces, and together they are the length the query
// says.
TEST_F(VoicevoxCore, SpeaksAndStreams) {
  const char *directory = std::getenv("PHANTOM_VOICEVOX_DIR");
  if (!directory || !*directory)
    GTEST_SKIP() << "set PHANTOM_VOICEVOX_DIR to the downloader's folder";
  settings().onnxruntime = PH_TEST_VOICEVOX_ONNXRUNTIME;
  settings().acceleration = PhVoicevoxSettings::Acceleration::Cpu;
  std::vector<std::string> files;
  std::error_code ec;
  for (const auto &entry :
       fs::directory_iterator(fs::path(directory) / "models" / "vvms", ec))
    if (entry.path().extension() == ".vvm")
      files.push_back(entry.path().string());
  std::sort(files.begin(), files.end());
  ASSERT_FALSE(files.empty()) << "no .vvm in " << directory;
  // Named as a node names it: the asset's id.
  const std::string model = "voicevox-spoken-model";
  auto asset = std::static_pointer_cast<PhVoicevoxModelResource>(
      resources().createInternal(
          model, [] { return std::make_shared<PhVoicevoxModelResource>(); }));
  ASSERT_TRUE(asset && asset->loadSource(files.front()));
  EXPECT_FALSE(asset->voices().empty()) << asset->voiceNames();
  PhVoicevoxCoreProvider provider;
  provider.setDictionaryDirectory(PH_TEST_OPEN_JTALK_DIC);
  const auto voices = provider.speechVoices(model);
  ASSERT_FALSE(voices.empty()) << "no voices in " << model;
  auto started = std::chrono::steady_clock::now();
  provider.prepareSpeech(model, voices.front().id);
  const auto seconds = [](auto since) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         since)
        .count();
  };
  std::printf("  %zu voices; '%s' ready in %.2f s\n", voices.size(),
              voices.front().name.c_str(), seconds(started));

  for (const float pitch : {0.0f, 12.0f}) {
    PhAiSpeechRequest request;
    request.model = model;
    request.voice = voices.front().id;
    request.text = "こんにちは、ファントムスタジオです。今日はいい天気ですね。";
    request.pitch = pitch;
    std::vector<float> heard;
    int pieces = 0;
    int rate = 0;
    double first = 0;
    // Played from the first piece on: how far the latest piece missed the
    // moment it was due (positive is a gap heard).
    double worstLate = 0;
    started = std::chrono::steady_clock::now();
    const auto response = provider.synthesize(
        request, [&](std::span<const float> samples, int sampleRate) {
          if (samples.empty())
            return true; // held back, asking whether to go on
          const double now = seconds(started);
          if (pieces == 0)
            first = now;
          else
            worstLate = std::max(
                worstLate, now - first - double(heard.size()) / sampleRate);
          heard.insert(heard.end(), samples.begin(), samples.end());
          rate = sampleRate;
          ++pieces;
          return true;
        });
    ASSERT_TRUE(response.ok) << response.errorMessage;
    const double took = seconds(started);
    std::printf("  pitch %+.0f: %.2f s of speech in %d pieces, first after "
                "%.2f s, all in %.2f s (real-time factor %.2f), latest "
                "piece %+.3f s\n",
                pitch, double(heard.size()) / rate, pieces, first, took,
                took / (double(heard.size()) / rate), worstLate);
    EXPECT_EQ(rate, 24000);
    EXPECT_GE(pieces, 2) << "it did not stream";
    EXPECT_LE(worstLate, 0.0) << "it ran dry";
    EXPECT_GT(heard.size(), size_t(2 * rate)) << "under two seconds";
    float peak = 0;
    for (const float s : heard)
      peak = std::max(peak, std::abs(s));
    EXPECT_GT(peak, 0.05f) << "silence";
  }

  // Told to stop at the first chance (held back or not), it stops.
  PhAiSpeechRequest request;
  request.model = model;
  request.voice = voices.front().id;
  request.text = "これは止められる長い文章です。最後まで話しません。";
  int pieces = 0;
  const auto response = provider.synthesize(
      request, [&](std::span<const float>, int) { return ++pieces < 1; });
  EXPECT_TRUE(response.ok);
  EXPECT_EQ(pieces, 1);

  // A voice the model does not have is not looked for elsewhere.
  request.voice = "999999";
  EXPECT_NE(provider.synthesize(request, {}).errorMessage.find("has no voice"),
            std::string::npos);
  resources().destroy(model);
}
