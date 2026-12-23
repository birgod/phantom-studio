#pragma once

#include <audio/plugin/PhAudioPlugin.hpp>

#include <string>
#include <vector>

// CLAP: https://cleveraudio.org. A file (a bundle on macOS) may have several
// plugins in it.
class PhClapFormat : public PhAudioPluginFormat {
private:
  std::vector<std::string> _folders;

public:
  // Where the system has them, and CLAP_PATH; or just `folders`.
  PhClapFormat();
  explicit PhClapFormat(std::vector<std::string> folders);

  std::string name() const override { return "CLAP"; }
  std::vector<PhAudioPluginCandidate> candidates() const override;
  std::vector<PhAudioPluginInfo> look(const std::string &path) override;
  std::unique_ptr<PhAudioPlugin> open(const PhAudioPluginInfo &info,
                                      PhAudioPluginHost &host,
                                      std::string &why) override;
};
