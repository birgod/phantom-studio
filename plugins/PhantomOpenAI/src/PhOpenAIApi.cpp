#include "PhOpenAIApi.hpp"

#include <ai/PhAiProvider.hpp>
#include <audio/PhPcm16Decoder.hpp>
#include <math/PhRandom.hpp>
#include <os/PhEnvironment.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhOpenAISettings.hpp"

using Json = PhArchive;

namespace {
constexpr const char *kOpenAiUrl = "https://api.openai.com";
} // namespace

std::string PhOpenAIApi::key() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  // How CI and headless runs supply one without a settings file to write to.
  return PhEnvironment::get("OPENAI_API_KEY").value_or("");
}

std::string PhOpenAIApi::base() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->baseUrl.empty())
    return settings->baseUrl;
  return kOpenAiUrl;
}

bool PhOpenAIApi::isOpenAI() { return base() == kOpenAiUrl; }

bool PhOpenAIApi::chatCompletions() {
  const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
  const PhOpenAIApiKind api = settings ? settings->api : PhOpenAIApiKind::Auto;
  return api == PhOpenAIApiKind::ChatCompletions ||
         (api == PhOpenAIApiKind::Auto && !isOpenAI());
}

bool PhOpenAIApi::missingKey(const std::string &key) {
  return key.empty() && isOpenAI();
}

PhHttpClient PhOpenAIApi::client(const std::string &key, int connectSeconds,
                                 int readSeconds) {
  PhHttpClient client(base());
  client.setConnectionTimeout(connectSeconds);
  client.setReadTimeout(readSeconds);
  phAiHttpDefaults(client);
  if (!key.empty())
    client.setBearerToken(key);
  return client;
}

PhAiResponse
PhOpenAIApi::transcribe(std::span<const float> samples, int sampleRate,
                        const PhOpenAIProtocol::Transcription &transcription) {
  PhAiResponse out;
  const std::string apiKey = key();
  if (missingKey(apiKey)) {
    out.errorMessage = kNoKey;
    return out;
  }
  const auto form = PhOpenAIProtocol::buildTranscription(
      samples, sampleRate, transcription, "PhantomStudio" + PhRandom::randId());
  if (!form) {
    out.errorMessage = "nothing was recorded";
    return out;
  }
  PhHttpClient http = client(apiKey, 10, 120);
  const PhHttpClient::Response resp =
      http.post("/v1/audio/transcriptions", form->body, form->contentType);
  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }
  return PhOpenAIProtocol::readTranscription(Json::fromJson(resp.body));
}

PhAiResponse
PhOpenAIApi::speak(const PhOpenAIProtocol::Speech &speech,
                   const PhSpeechSynthesizer::AudioCallback &onAudio) {
  PhAiResponse out;
  const std::string apiKey = key();
  if (missingKey(apiKey)) {
    out.errorMessage = kNoKey;
    return out;
  }
  // The audio streams as it is made: each piece is handed on as it arrives.
  PhHttpClient http = client(apiKey, 10, 120);
  PhPcm16Decoder decoder;
  std::vector<float> samples;
  std::string error;
  const int status = http.postStream(
      "/v1/audio/speech", PhOpenAIProtocol::buildSpeech(speech).toJson(),
      "application/json",
      [&](const char *data, size_t size) {
        samples.clear();
        decoder.push(data, size, samples);
        return samples.empty() || !onAudio ||
               onAudio(samples, PhOpenAIProtocol::kSpeechSampleRate);
      },
      {}, &error);
  if (status < 200 || status >= 300) {
    out.errorMessage =
        status == 0
            ? "cannot reach " + base()
            : "HTTP " + std::to_string(status) +
                  (error.empty() ? std::string()
                                 : ": " + PhOpenAIProtocol::readError(error));
    return out;
  }
  out.ok = true;
  return out;
}
