#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where the local GGUF model lives. Not a credential, but the same shape of
// answer: personal to this machine (models are large and live wherever the
// person keeps them), and needed by a provider that must work headless.
class PhLlamaSettings : public PhSettings {
public:
  std::string modelPath;
};
