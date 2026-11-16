#include "PhGeminiApi.hpp"

#include <network/PhHttpClient.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhGeminiSettings.hpp"

#include <cstdlib>

#include <nlohmann/json.hpp>

using Json = nlohmann::json;

namespace {
constexpr const char *kDefaultModel = "gemini-3.8-flash";
constexpr const char *kApiUrl = "https://generativelanguage.googleapis.com";

PhHttpClient client() {
  PhHttpClient http(kApiUrl);
  http.setConnectionTimeout(10);
  http.setReadTimeout(120);
  return http;
}

std::string failure(const PhHttpClient::Response &resp) {
  return "HTTP " + std::to_string(resp.status) +
         (resp.body.empty() ? "" : ": " + resp.body);
}
} // namespace

std::string PhGeminiApi::key() {
  if (const auto *settings = PhSettingsServer::section<PhGeminiSettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  // How CI and headless runs supply one without a settings file to write to.
  if (const char *key = std::getenv("GEMINI_API_KEY"); key && *key)
    return key;
  const char *fallback = std::getenv("GOOGLE_API_KEY");
  return fallback ? fallback : std::string{};
}

std::string PhGeminiApi::defaultModel() {
  if (const auto *settings = PhSettingsServer::section<PhGeminiSettings>();
      settings && !settings->model.empty())
    return settings->model;
  return kDefaultModel;
}

std::vector<std::string> PhGeminiApi::models() {
  return {defaultModel(), "gemini-3.7-flash", "gemini-3.1-pro-preview",
          "gemini-3.5-flash-lite"};
}

PhAiResponse
PhGeminiApi::transcribe(std::span<const float> samples, int sampleRate,
                        const PhGeminiProtocol::Transcription &transcription) {
  PhAiResponse out;
  const std::string apiKey = key();
  if (apiKey.empty()) {
    out.errorMessage = kNoKey;
    return out;
  }
  const auto [path, body] = PhGeminiProtocol::buildTranscription(
      samples, sampleRate, transcription, defaultModel());
  PhHttpClient http = client();
  const PhHttpClient::Response resp = http.post(
      path, body.dump(), "application/json", {{"x-goog-api-key", apiKey}});
  if (!resp.ok()) {
    out.errorMessage = failure(resp);
    return out;
  }
  return PhGeminiProtocol::readTranscription(
      Json::parse(resp.body, nullptr, false));
}

PhAiResponse
PhGeminiApi::speak(const PhGeminiProtocol::Speech &speech,
                   const PhSpeechSynthesizer::AudioCallback &onAudio) {
  PhAiResponse out;
  const std::string apiKey = key();
  if (apiKey.empty()) {
    out.errorMessage = kNoKey;
    return out;
  }
  PhHttpClient http = client();
  const PhHttpClient::Response resp = http.post(
      "/v1beta/interactions", PhGeminiProtocol::buildSpeech(speech).dump(),
      "application/json", {{"x-goog-api-key", apiKey}});
  if (!resp.ok()) {
    out.errorMessage = failure(resp);
    return out;
  }
  std::vector<float> samples;
  int sampleRate = 0;
  if (!PhGeminiProtocol::readSpeech(Json::parse(resp.body, nullptr, false),
                                    samples, sampleRate, out.errorMessage))
    return out;
  out.ok = true;
  if (onAudio && !samples.empty())
    onAudio(samples, sampleRate);
  return out;
}
