#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Which of the API's ways to talk is used. Auto: OpenAI's own is asked by
// the Responses API, another address by Chat Completions, which every server
// "compatible with OpenAI" has and many have alone.
enum class PhOpenAIApiKind { Auto, Responses, ChatCompletions };

// Declared by the plugin: the engine lists no provider's settings, they appear
// wherever settings appear as soon as the plugin loads.
//
// User scope because a credential is personal and must never be committed, and
// Runtime domain because the provider it configures has to work headless.
class PhOpenAISettings : public PhSettings {
public:
  std::string apiKey;
  // Empty: gpt-5.5 at OpenAI, the server's first model elsewhere.
  std::string model;
  std::string embeddingModel = "text-embedding-3-small";
  // Where the API is: OpenAI's, or a server with the same API (a local text
  // to speech server answers /v1/audio/speech).
  std::string baseUrl = "https://api.openai.com";
  PhOpenAIApiKind api = PhOpenAIApiKind::Auto;
  // Empty: the model's own. "none" turns a local thinking model's long
  // thinking off, which is most of its time.
  std::string reasoningEffort;

  // The models it has, for a dropdown: asked in the background, so none the
  // first time.
  std::string modelOptions() const;
  std::string embeddingModelOptions() const;
  std::string reasoningEffortOptions() const;

  void applied() override;

private:
  // What its models were asked with.
  std::string _modelsFrom;
};
