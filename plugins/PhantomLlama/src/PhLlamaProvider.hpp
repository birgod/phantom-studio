#pragma once

#include <ai/PhAiProvider.hpp>

#include <memory>
#include <string>
#include <vector>

// Local LLM provider backed by llama.cpp (provider name "llama"). Runs GGUF
// models on-device, so it plugs into the same AI machinery as the API providers
// (PhLlmNode / PhAgentSession / chat UI) with no network. A model is a GGUF
// asset of the project (PhLlamaModelResource) or a path; Default is the
// setting, then PHANTOM_LLAMA_MODEL, then the project's first GGUF. The loaded
// model is cached and
// reused; complete() is serialized (a single llama context is not reentrant).
class PhLlamaProvider : public PhAiProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLlamaProvider();
  ~PhLlamaProvider() override;

  std::string name() const override { return "llama"; }
  std::string displayName() const override { return "Llama (local)"; }
  bool supportsTools() const override { return true; }
  bool supportsStreaming() const override { return true; }
  bool supportsSchema() const override { return true; }
  bool supportsEmbedding() const override { return true; }
  std::string defaultModel() const override;
  bool modelsAreLocal() const override { return true; }
  std::vector<std::string> modelNames(std::stop_token stop = {}) const override;

  PhAiResponse complete(const PhAiRequest &request) override;
  PhAiResponse complete(const PhAiRequest &request,
                        const TokenCallback &onToken) override;
  std::vector<float> embed(const std::string &text) override;
};
