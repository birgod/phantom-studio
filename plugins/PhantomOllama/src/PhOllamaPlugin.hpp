#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// Registers the Ollama provider with the AI server.
class PhOllamaPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOllamaPlugin();
  ~PhOllamaPlugin() override;

  PhOllamaPlugin(const PhOllamaPlugin &) = delete;
  PhOllamaPlugin &operator=(const PhOllamaPlugin &) = delete;
  PhOllamaPlugin(PhOllamaPlugin &&) = delete;
  PhOllamaPlugin &operator=(PhOllamaPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOllamaPlugin)
