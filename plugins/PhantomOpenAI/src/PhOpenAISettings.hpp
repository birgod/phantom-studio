#pragma once

#include <PhSettings.hpp>
#include <string>

// Declared by the plugin: the engine lists no provider's settings, they appear
// wherever settings appear as soon as the plugin loads.
//
// User scope because a credential is personal and must never be committed, and
// Runtime domain because the provider it configures has to work headless.
class PhOpenAISettings : public PhSettings {
public:
  std::string apiKey;
  std::string model;
};
