#include <PhEngine.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <codec/PhCodecs.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/ai/PhTextToSpeechNode.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhVoicevoxApi.hpp"
#include "PhVoicevoxQuery.hpp"
#include "PhVoicevoxSettings.hpp"
#include "PhVoicevoxSpeakers.hpp"
#include "PhVoicevoxVoiceNodes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <numbers>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using Json = PhArchive;

namespace {
// A WAV file of interleaved samples, in a string.
std::string wavBytes(const float *samples, size_t frames, int channels,
                     int rate) {
  PhByteArray bytes;
  PhEncodeAudio({samples, frames, channels, rate}, "wav", bytes);
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

const Json kSpeakers = Json::fromJson(R"([
  {"name": "ずんだもん", "speaker_uuid": "388f",
   "styles": [{"name": "ノーマル", "id": 3, "type": "talk"},
              {"name": "あまあま", "id": 1, "type": "talk"},
              {"name": "ハミング", "id": 3001, "type": "frame_decode"},
              {"name": "ささやき", "id": 22, "type": "streaming_talk"}]},
  {"name": "春日部つむぎ", "speaker_uuid": "35b2",
   "styles": [{"name": "ノーマル", "id": 8}]}
])");

// An audio query as the engine makes one: two moras, one of them unvoiced.
Json audioQuery() {
  return Json::fromJson(R"({
    "accent_phrases": [{
      "moras": [{"text": "コ", "pitch": 5.8},
                {"text": "ン", "pitch": 0.0}],
      "accent": 1,
      "pause_mora": {"text": "、", "pitch": 0.0}
    }],
    "speedScale": 1.0, "pitchScale": 0.0, "intonationScale": 1.0,
    "volumeScale": 1.0, "outputSamplingRate": 24000, "outputStereo": false
  })");
}

// The engine's HTTP API, enough of it to be spoken to.
class FakeEngine {
public:
  PhHttpServer server;
  std::mutex mutex;
  std::vector<std::string> texts;    // what /audio_query was asked to say
  std::vector<std::string> speakers; // which style each request named
  std::vector<Json> synthesized;     // the queries /synthesis was given
  std::vector<std::string> initialized;
  int failWith = 0;

  FakeEngine() {
    server.get("/speakers",
               [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
                 reply.set(200, kSpeakers.toJson(), "application/json");
               });
    server.post("/audio_query", [this](const PhHttpServer::Request &request,
                                       PhHttpServer::Reply &reply) {
      std::lock_guard lock(mutex);
      if (failWith) {
        reply.set(failWith, R"({"detail": "speaker not found"})",
                  "application/json");
        return;
      }
      texts.push_back(request.param("text"));
      speakers.push_back(request.param("speaker"));
      reply.set(200, audioQuery().toJson(), "application/json");
    });
    server.post("/synthesis", [this](const PhHttpServer::Request &request,
                                     PhHttpServer::Reply &reply) {
      std::lock_guard lock(mutex);
      synthesized.push_back(Json::fromJson(request.body));
      // 0.1 s at 24 kHz, stereo: left 0.5, right 0.25.
      std::vector<float> samples(2 * 2400);
      for (size_t f = 0; f < 2400; ++f) {
        samples[2 * f] = 0.5f;
        samples[2 * f + 1] = 0.25f;
      }
      reply.set(200, wavBytes(samples.data(), 2400, 2, 24000), "audio/wav");
    });
    server.post("/initialize_speaker", [this](const PhHttpServer::Request &r,
                                              PhHttpServer::Reply &reply) {
      std::lock_guard lock(mutex);
      initialized.push_back(r.param("speaker") + "/" + r.param("skip_reinit"));
      reply.set(204, "");
    });
    EXPECT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  }

  std::string url() const {
    return "http://127.0.0.1:" + std::to_string(server.port());
  }
};

class VoicevoxApi : public ::testing::Test {
protected:
  FakeEngine engine;
  PhVoicevoxApi api;

  void SetUp() override { api.setEngineUrl(engine.url()); }

  // Says `request`, keeping what comes back.
  PhAiResponse say(const PhVoicevoxSpeech &request, std::vector<float> &heard,
                   int &rate) {
    return api.synthesize(
        request, [&](std::span<const float> samples, int sampleRate) {
          heard.insert(heard.end(), samples.begin(), samples.end());
          rate = sampleRate;
          return true;
        });
  }
};
} // namespace

// One voice per style that talks; humming and singing do not read text.
TEST(PhVoicevoxQuery, ListsTheStylesThatTalk) {
  const auto voices = phVoicevoxVoices(kSpeakers);
  ASSERT_EQ(voices.size(), 4u);
  EXPECT_EQ(voices[0].id, "3");
  EXPECT_EQ(voices[0].name, "ずんだもん (ノーマル)");
  EXPECT_EQ(voices[1].id, "1");
  EXPECT_EQ(voices[2].id, "22"); // 0.17's models stream their talk
  EXPECT_EQ(voices[3].id, "8");  // an older engine says no type
  EXPECT_EQ(voices[3].language, "ja");
  EXPECT_TRUE(phVoicevoxVoices(Json::object()).empty());
}

// Pitch is semitones on each voiced mora; unvoiced ones stay unvoiced.
TEST(PhVoicevoxQuery, PutsTheControlsOnTheQuery) {
  Json query = audioQuery();
  PhVoicevoxSpeech request;
  request.speed = 1.25f;
  request.intonation = 0.5f;
  request.pitch = 12.0f; // an octave
  request.volume = 0.5f;
  request.prePhonemeLength = 0.3f;
  phVoicevoxApply(query, request);
  EXPECT_FLOAT_EQ(query["speedScale"].as<float>(), 1.25f);
  EXPECT_FLOAT_EQ(query["intonationScale"].as<float>(), 0.5f);
  EXPECT_FLOAT_EQ(query["volumeScale"].as<float>(), 0.5f);
  EXPECT_FLOAT_EQ(query["prePhonemeLength"].as<float>(), 0.3f);
  EXPECT_FLOAT_EQ(query["postPhonemeLength"].as<float>(), 0.1f);
  EXPECT_FLOAT_EQ(query["pitchScale"].as<float>(), 0.0f);
  const auto &moras = query["accent_phrases"][0]["moras"];
  EXPECT_NEAR(std::exp(moras[0]["pitch"].asDouble()), 2.0 * std::exp(5.8),
              1e-6);
  EXPECT_EQ(moras[1]["pitch"].asDouble(), 0.0);
  EXPECT_EQ(query["accent_phrases"][0]["pause_mora"]["pitch"].asDouble(), 0.0);
}

TEST_F(VoicevoxApi, ListsTheEnginesVoices) {
  const auto voices = api.voices();
  ASSERT_EQ(voices.size(), 4u);
  EXPECT_EQ(voices[0].name, "ずんだもん (ノーマル)");
}

// Asks for the query in the named voice, puts the controls on it, and hands
// back what /synthesis made, as mono at its own rate.
TEST_F(VoicevoxApi, SaysASentenceInTheNamedVoice) {
  PhVoicevoxSpeech request;
  request.voice = "1";
  request.text = "こんにちは、世界 & 皆さん";
  request.speed = 1.5f;
  std::vector<float> heard;
  int rate = 0;
  const auto response = say(request, heard, rate);
  ASSERT_TRUE(response.ok) << response.errorMessage;
  EXPECT_EQ(rate, 24000);
  ASSERT_EQ(heard.size(), 2400u);
  EXPECT_NEAR(heard[100], 0.375f, 1e-3f); // the two channels, averaged

  std::lock_guard lock(engine.mutex);
  ASSERT_EQ(engine.texts.size(), 1u);
  EXPECT_EQ(engine.texts[0], request.text); // escaped on the way
  EXPECT_EQ(engine.speakers[0], "1");
  ASSERT_EQ(engine.synthesized.size(), 1u);
  EXPECT_FLOAT_EQ(engine.synthesized[0]["speedScale"].as<float>(), 1.5f);
}

TEST_F(VoicevoxApi, NoVoiceNamedIsTheFirst) {
  PhVoicevoxSpeech request;
  request.text = "はい";
  std::vector<float> heard;
  int rate = 0;
  ASSERT_TRUE(say(request, heard, rate).ok);
  std::lock_guard lock(engine.mutex);
  ASSERT_EQ(engine.speakers.size(), 1u);
  EXPECT_EQ(engine.speakers[0], "3");
}

TEST_F(VoicevoxApi, TheEnginesReasonIsPassedOn) {
  engine.failWith = 422;
  PhVoicevoxSpeech request;
  request.voice = "999";
  request.text = "はい";
  std::vector<float> heard;
  int rate = 0;
  const auto response = say(request, heard, rate);
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("422"), std::string::npos);
  EXPECT_NE(response.errorMessage.find("speaker not found"), std::string::npos);
  EXPECT_TRUE(heard.empty());
}

// Not running is the usual case before the app is opened: no voices, and a
// sentence says where the engine was looked for.
TEST_F(VoicevoxApi, NotRunningIsSaidPlainly) {
  const std::string url = engine.url();
  engine.server.stop();
  EXPECT_TRUE(api.voices().empty());
  PhVoicevoxSpeech request;
  request.voice = "3";
  request.text = "はい";
  std::vector<float> heard;
  int rate = 0;
  const auto response = say(request, heard, rate);
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("not running at " + url),
            std::string::npos)
      << response.errorMessage;
}

TEST_F(VoicevoxApi, GetsTheVoiceReadyWithoutReloadingIt) {
  api.prepare("8");
  api.prepare(""); // the first
  std::lock_guard lock(engine.mutex);
  EXPECT_EQ(engine.initialized, (std::vector<std::string>{"8/true", "3/true"}));
}

// The whole way: a VOICEVOX API Voice node wired into a Text to Speech node
// says two sentences through the engine at the settings' address, with the
// voice node's controls.
TEST_F(VoicevoxApi, AVoiceNodeSpeaksThroughTheEngine) {
  PhSettingsServer settings;
  settings.initialize();
  settings.discoverSections();
  PhSettingsServer::section<PhVoicevoxSettings>()->engineUrl = engine.url();

  PhGraphScene scene;
  auto voiceNode = std::make_shared<PhVoicevoxApiVoiceNode>();
  auto ttsNode = std::make_shared<PhTextToSpeechNode>();
  auto *voice = voiceNode.get();
  auto *tts = ttsNode.get();
  scene.graph().addNode(std::move(voiceNode));
  scene.graph().addNode(std::move(ttsNode));
  ASSERT_TRUE(scene.graph().connect(voice->findOutput("voice"),
                                    tts->findInput("voice")));
  voice->setVoice("8");
  voice->setVolume(0.5f);

  // The dropdown asks the engine off the calling thread, and has it.
  std::string choices;
  const auto asked = std::chrono::steady_clock::now();
  while (choices.find("\n8\t") == std::string::npos &&
         std::chrono::steady_clock::now() - asked < std::chrono::seconds(5)) {
    choices = voice->voiceChoices();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_NE(choices.find("\tDefault (ずんだもん (ノーマル))"),
            std::string::npos)
      << choices;
  EXPECT_NE(choices.find("\n8\t"), std::string::npos) << choices;

  scene.start();
  const uint64_t done = tts->findOutput("done")->revision();
  tts->findInput("text")->setValue(
      PhVariant(std::string("おはよう。またね。")));

  size_t heard = 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (tts->findOutput("done")->revision() == done &&
         std::chrono::steady_clock::now() < deadline) {
    const uint64_t before = tts->findOutput("audio")->revision();
    scene.graph().process();
    if (tts->findOutput("audio")->revision() != before)
      heard += tts->findOutput("audio")
                   ->value()
                   .getAs<PhAudioBuffer>()
                   ->samples()
                   .size();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_GT(tts->findOutput("done")->revision(), done)
      << tts->findOutput("error")->value().toString();
  EXPECT_EQ(heard, 2u * 2400u);
  scene.stop();
  {
    std::lock_guard lock(engine.mutex);
    EXPECT_EQ(engine.texts,
              (std::vector<std::string>{"おはよう。", "またね。"}));
    EXPECT_EQ(engine.speakers, (std::vector<std::string>{"8", "8"}));
    ASSERT_FALSE(engine.synthesized.empty());
    EXPECT_FLOAT_EQ(engine.synthesized[0]["volumeScale"].as<float>(), 0.5f);
  }
  PhVoicevoxSpeakers::release();
  settings.finalize();
}

// A real engine, when one is named: PHANTOM_VOICEVOX_ENGINE_URL (the app's
// own is http://127.0.0.1:50021). It says something in its first voice, and
// an octave up is still something said.
TEST(VoicevoxApiRealEngine, SaysSomething) {
  const char *url = std::getenv("PHANTOM_VOICEVOX_ENGINE_URL");
  if (!url || !*url)
    GTEST_SKIP() << "set PHANTOM_VOICEVOX_ENGINE_URL to a running engine";
  PhVoicevoxApi api;
  api.setEngineUrl(url);
  const auto voices = api.voices();
  ASSERT_FALSE(voices.empty()) << "no engine at " << url;
  api.prepare(voices.front().id);

  for (const float pitch : {0.0f, 12.0f}) {
    PhVoicevoxSpeech request;
    request.voice = voices.front().id;
    request.text = "こんにちは、ファントムスタジオです。";
    request.pitch = pitch;
    std::vector<float> heard;
    int rate = 0;
    const auto response = api.synthesize(
        request, [&](std::span<const float> samples, int sampleRate) {
          heard.insert(heard.end(), samples.begin(), samples.end());
          rate = sampleRate;
          return true;
        });
    ASSERT_TRUE(response.ok) << response.errorMessage;
    ASSERT_GT(rate, 0);
    EXPECT_GT(heard.size(), size_t(rate)) << "less than a second of speech";
    float peak = 0;
    for (const float s : heard)
      peak = std::max(peak, std::abs(s));
    EXPECT_GT(peak, 0.05f) << "silence";
  }
}
