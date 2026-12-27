#include "PhOllamaProvider.hpp"

#include <network/PhHttpClient.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhOllamaSettings.hpp"

#include <algorithm>

namespace {
using Json = PhArchive;

PhOllamaSettings settings() {
  if (const auto *section = PhSettingsServer::section<PhOllamaSettings>())
    return *section;
  return {};
}

PhHttpClient client(const PhOllamaSettings &s, int readSeconds,
                    std::stop_token stop = {}) {
  PhHttpClient http(s.url);
  http.setConnectionTimeout(5);
  http.setReadTimeout(readSeconds);
  phAiHttpDefaults(http, stop);
  return http;
}

std::string failure(const PhOllamaSettings &s, int status,
                    const std::string &body) {
  if (status == 0)
    return "Ollama does not answer at " + s.url +
           ": start it (ollama serve), or set its address in Settings > AI > "
           "Ollama";
  const std::string said = PhOllamaProtocol::errorOf(body);
  return "Ollama: " + (said.empty() ? "HTTP " + std::to_string(status) : said);
}

// A model that does not think refuses `think` in some versions; asked again
// without it.
bool refusesThinking(int status, const std::string &body) {
  return status == 400 &&
         PhOllamaProtocol::errorOf(body).find("think") != std::string::npos;
}
} // namespace

std::string PhOllamaProvider::defaultModel() const { return settings().model; }

std::vector<std::string>
PhOllamaProvider::modelNames(std::stop_token stop) const {
  const PhOllamaSettings s = settings();
  PhHttpClient http = client(s, 10, std::move(stop));
  const PhHttpClient::Response response = http.get("/api/tags");
  std::vector<std::string> models;
  // Kept in a variable: a range-for over a member of a temporary reads it
  // after the temporary is gone.
  const Json listed = response.ok() ? Json::fromJson(response.body) : Json();
  for (const auto &model : listed["models"].elements())
    if (std::string name = model.value("name", ""); !name.empty())
      models.push_back(std::move(name));
  std::sort(models.begin(), models.end());
  if (!s.model.empty() &&
      std::find(models.begin(), models.end(), s.model) == models.end())
    models.insert(models.begin(), s.model);
  return models;
}

PhOllamaProtocol::Options PhOllamaProvider::settingsOptions() {
  const PhOllamaSettings s = settings();
  return {s.thinking, s.contextLength, s.keepAliveMinutes};
}

PhAiResponse PhOllamaProvider::complete(const PhAiRequest &request) {
  return chat(request, settingsOptions());
}

PhAiResponse PhOllamaProvider::complete(const PhAiRequest &request,
                                        const TokenCallback &onToken) {
  return chat(request, settingsOptions(), onToken);
}

PhAiResponse PhOllamaProvider::chat(const PhAiRequest &request,
                                    PhOllamaProtocol::Options options,
                                    const TokenCallback &onToken) const {
  const PhOllamaSettings s = settings();
  if (options.contextLength == 0)
    options.contextLength = s.contextLength;
  if (options.keepAliveMinutes == 0)
    options.keepAliveMinutes = s.keepAliveMinutes;
  std::string model = request.model.empty() ? s.model : request.model;
  if (model.empty())
    if (const auto models = modelNames(); !models.empty())
      model = models.front();
  if (model.empty()) {
    PhAiResponse out;
    out.errorMessage = "Ollama has no model: pull one (ollama pull qwen3), or "
                       "name one in Settings > AI > Ollama";
    return out;
  }

  PhHttpClient http = client(s, 600, request.stop);
  const bool stream = static_cast<bool>(onToken);
  Json body = PhOllamaProtocol::buildChat(request, model, options, stream);
  for (int attempt = 0; attempt < 2; ++attempt) {
    int status = 0;
    std::string errorBody;
    PhAiResponse out;
    if (stream) {
      PhOllamaProtocol::Stream reading(onToken);
      status = http.postStream(
          "/api/chat", body.toJson(), "application/json",
          [&](const char *data, size_t size) {
            reading.feed(data, size);
            return true;
          },
          {}, &errorBody);
      if (status >= 200 && status < 300)
        return reading.finish();
    } else {
      const PhHttpClient::Response response =
          http.post("/api/chat", body.toJson(), "application/json");
      if (response.ok())
        return PhOllamaProtocol::readChat(Json::fromJson(response.body));
      status = response.status;
      errorBody = response.body;
    }
    if (attempt == 0 && refusesThinking(status, errorBody)) {
      body.remove("think");
      continue;
    }
    out.errorMessage = failure(s, status, errorBody);
    return out;
  }
  return {};
}

std::vector<float> PhOllamaProvider::embed(const std::string &text) {
  const PhOllamaSettings s = settings();
  PhHttpClient http = client(s, 120);
  const PhHttpClient::Response response = http.post(
      "/api/embed",
      Json::object({{"model", s.embeddingModel}, {"input", text}}).toJson(),
      "application/json");
  if (!response.ok())
    return {};
  std::vector<float> out;
  const Json answer = Json::fromJson(response.body);
  for (const auto &v : answer["embeddings"][0].elements())
    out.push_back(v.as<float>());
  return out;
}
