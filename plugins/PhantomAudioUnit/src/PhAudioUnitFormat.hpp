#pragma once

#include <audio/plugin/PhAudioPlugin.hpp>

#include <string>
#include <vector>

// Audio Units, which macOS keeps a list of: a plugin has no path here, but the
// three codes of its kind, itself and its maker ("aumu:dls :appl").
class PhAudioUnitFormat : public PhAudioPluginFormat {
public:
  std::string name() const override { return "AudioUnit"; }
  std::vector<PhAudioPluginCandidate> candidates() const override;
  std::vector<PhAudioPluginInfo> look(const std::string &path) override;
  std::unique_ptr<PhAudioPlugin> open(const PhAudioPluginInfo &info,
                                      PhAudioPluginHost &host,
                                      std::string &why) override;
  bool runsThemToLook() const override { return false; }
};
