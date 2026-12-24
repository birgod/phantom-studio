#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Which OpenColorIO configuration a project's colours are managed by. One for
// the project, as it is what gives every scene's display and view names their
// meaning; which of them is shown is each scene's (PhViewTransformComponent3d).
class PhOpenColorIOSettings : public PhSettings {
public:
  // One of those OpenColorIO comes with, by its full name; empty is
  // PhOpenColorIOProvider::kDefaultConfig.
  std::string builtinConfig;
  // A configuration of the project's own (.ocio, .ocioz), in its place.
  std::string configFile;

  std::string builtinConfigOptions() const;

  void applied() override;
};
