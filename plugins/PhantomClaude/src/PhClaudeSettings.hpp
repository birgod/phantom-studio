#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Declared by the plugin, not by the engine: nothing in the engine lists it,
// and it appears wherever settings appear as soon as the plugin is loaded.
//
// User scope because a credential is personal and must never be committed, and
// Runtime domain because the provider it configures has to work headless.
class PhClaudeSettings : public PhSettings {
public:
  std::string apiKey;
  std::string model;
};
