#pragma once

#include <audio/plugin/PhAudioPlugin.hpp>

#include <string>
#include <vector>

// VST3: https://steinbergmedia.github.io/vst3_dev_portal. A file (mostly a
// bundle: a folder) may have several plugins in it.
class PhVst3Format : public PhAudioPluginFormat {
private:
  std::vector<std::string> _folders;

public:
  // Where the system has them; or just `folders`.
  PhVst3Format();
  explicit PhVst3Format(std::vector<std::string> folders);

  std::string name() const override { return "VST3"; }
  std::vector<PhAudioPluginCandidate> candidates() const override;
  std::vector<PhAudioPluginInfo> look(const std::string &path) override;
  std::unique_ptr<PhAudioPlugin> open(const PhAudioPluginInfo &info,
                                      PhAudioPluginHost &host,
                                      std::string &why) override;
};
