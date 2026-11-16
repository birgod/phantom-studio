#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomLlama: registers the local llama.cpp provider (name "llama") with
// PhAiServer so the editor agent, PhLlmNode and PhAgentNode can run GGUF models
// on-device. The llama.cpp SDK is confined to this plugin (no vendor dep in
// Core).
class PhLlamaPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLlamaPlugin();
  ~PhLlamaPlugin() override;

  PhLlamaPlugin(const PhLlamaPlugin &) = delete;
  PhLlamaPlugin &operator=(const PhLlamaPlugin &) = delete;
  PhLlamaPlugin(PhLlamaPlugin &&) = delete;
  PhLlamaPlugin &operator=(PhLlamaPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhLlamaPlugin)
