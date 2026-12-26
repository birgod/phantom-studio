#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// What the sites ask of whoever uses them. This machine's own: an account is
// a person's, not a project's.
class PhOnlineAssetsSettings : public PhSettings {
public:
  std::string sketchfabToken;
};

// The API token for Sketchfab: the settings', then the secret `Sketchfab`,
// which is where it was kept before and what a launch can give. Empty for none.
std::string phSketchfabToken();
