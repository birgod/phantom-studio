#include "PhVoicevoxEngineProvider.hpp"
#include "PhVoicevoxQuery.hpp"
#include "PhVoicevoxSettings.hpp"
#include <PhHttpClient.hpp>
#include <PhSettingsServer.hpp>
#include <PhWav.hpp>
#include <cstdio>

using Json = nlohmann::json;

namespace {
// Query parameters carry the text: everything but RFC 3986's unreserved
// characters is escaped, UTF-8 byte by byte.
std::string escaped(const std::string &text) {
  std::string out;
  for (const unsigned char c : text) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      char hex[4];
      std::snprintf(hex, sizeof(hex), "%%%02X", c);
      out += hex;
    }
  }
  return out;
}

PhHttpClient client(const std::string &url, int readSeconds) {
  PhHttpClient http(url);
  http.setConnectionTimeout(2);
  http.setReadTimeout(readSeconds);
  return http;
}

// What went wrong, in the engine's words where it gave some.
std::string failure(const std::string &url, const PhHttpClient::Response &r) {
  if (r.status == 0)
    return "VOICEVOX engine is not running at " + url;
  std::string detail;
  const Json body = Json::parse(r.body, nullptr, false);
  if (body.is_object() && body.contains("detail"))
    detail = body["detail"].is_string() ? body["detail"].get<std::string>()
                                        : body["detail"].dump();
  return "VOICEVOX engine answered " + std::to_string(r.status) +
         (detail.empty() ? std::string() : ": " + detail);
}
} // namespace

std::string PhVoicevoxEngineProvider::engineUrl() const {
  if (!_engineUrl.empty())
    return _engineUrl;
  const auto *settings = PhSettingsServer::section<PhVoicevoxSettings>();
  return settings && !settings->engineUrl.empty()
             ? settings->engineUrl
             : PhVoicevoxSettings().engineUrl;
}

PhAiResponse PhVoicevoxEngineProvider::complete(const PhAiRequest &) {
  PhAiResponse response;
  response.errorMessage = displayName() + " speaks; it does not converse";
  return response;
}

std::vector<PhAiVoice>
PhVoicevoxEngineProvider::speechVoices(const std::string &) const {
  auto http = client(engineUrl(), 5);
  const auto r = http.get("/speakers");
  if (!r.ok())
    return {};
  return phVoicevoxVoices(Json::parse(r.body, nullptr, false));
}

PhAiSpeechControls PhVoicevoxEngineProvider::speechControls() const {
  PhAiSpeechControls controls;
  controls.speed = true;
  controls.pitch = true;
  controls.intonation = true;
  return controls;
}

void PhVoicevoxEngineProvider::prepareSpeech(const std::string &model,
                                             const std::string &voice) {
  std::string id = voice;
  if (id.empty()) {
    const auto voices = speechVoices(model);
    if (voices.empty())
      return;
    id = voices.front().id;
  }
  auto http = client(engineUrl(), 60);
  http.post("/initialize_speaker?speaker=" + escaped(id) + "&skip_reinit=true",
            "");
}

PhAiResponse
PhVoicevoxEngineProvider::synthesize(const PhAiSpeechRequest &request,
                                     const SpeechCallback &onAudio) {
  PhAiResponse response;
  const std::string url = engineUrl();
  std::string voice = request.voice;
  if (voice.empty()) {
    const auto voices = speechVoices(request.model);
    if (voices.empty()) {
      response.errorMessage =
          "VOICEVOX engine at " + url + " is not running, or has no voices";
      return response;
    }
    voice = voices.front().id;
  }

  // A long sentence on a CPU takes seconds.
  auto http = client(url, 120);
  const std::string speaker = "speaker=" + escaped(voice);
  const auto query = http.post(
      "/audio_query?text=" + escaped(request.text) + "&" + speaker, "");
  if (!query.ok()) {
    response.errorMessage = failure(url, query);
    return response;
  }
  Json audioQuery = Json::parse(query.body, nullptr, false);
  if (!audioQuery.is_object()) {
    response.errorMessage = "VOICEVOX engine sent an audio query that is not "
                            "JSON";
    return response;
  }
  phVoicevoxApply(audioQuery, request);

  const auto wav = http.post("/synthesis?" + speaker, audioQuery.dump());
  if (!wav.ok()) {
    response.errorMessage = failure(url, wav);
    return response;
  }
  PhWavAudio audio;
  std::string why;
  if (!phDecodeWav(wav.body, audio, &why)) {
    response.errorMessage =
        "VOICEVOX engine sent audio that cannot be read: " + why;
    return response;
  }
  // Mono, as speech is handed on (the engine is stereo only when asked).
  std::vector<float> mono(audio.samples.size() / audio.channels);
  for (size_t f = 0; f < mono.size(); ++f) {
    float sum = 0;
    for (int c = 0; c < audio.channels; ++c)
      sum += audio.samples[f * audio.channels + c];
    mono[f] = sum / audio.channels;
  }
  response.ok = true;
  if (onAudio && !mono.empty())
    onAudio(mono, audio.sampleRate);
  return response;
}
