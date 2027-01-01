#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where Ollama is and how it is asked when a node does not say (the agent
// panel). User scope: it is this machine's, or this person's server's;
// Runtime domain: a headless run uses it too.
class PhOllamaSettings : public PhSettings {
public:
  std::string url = "http://localhost:11434";
  std::string model;
  std::string embeddingModel = "nomic-embed-text";
  // Off: a thinking model (Qwen3, DeepSeek-R1) answers at once. Its thinking
  // is slow on a small machine.
  bool thinking = false;
  int contextLength = 8192;
  int keepAliveMinutes = 30;

  // The models it has, for a dropdown: asked in the background, so none the
  // first time.
  std::string modelOptions() const;
  std::string embeddingModelOptions() const;

  void applied() override;

private:
  // What its models were asked with.
  std::string _modelsFrom;
};
