#pragma once

#include "audio/plugin/PhAudioPlugin.hpp"
#include "reflection/PhApi.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhAudioPluginLooker;

/**
 * @brief The plugins of this machine
 *
 * Found by looking into each, which runs its code. So each is looked into once,
 * one at a time (step()), and what it said is kept in a file until it is
 * another. That is done in a process of its own where there is one to be had
 * (PhAudioPluginLooker): one that takes that down, or does not come back, is
 * let be until it is asked for again. So is one that took down this program,
 * which is known the next time by a mark that was left.
 *
 * Looking is for the main thread, asking for any.
 */
class PH_API PhAudioPluginLibrary {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Who looks into the plugins of a format; null when that is done here.
  using Elsewhere = std::function<std::unique_ptr<PhAudioPluginLooker>(
      const PhAudioPluginFormat &)>;

  // What it knows is kept in `folder`.
  explicit PhAudioPluginLibrary(std::filesystem::path folder,
                                Elsewhere elsewhere = {});
  ~PhAudioPluginLibrary();

  // By name.
  std::vector<PhAudioPluginInfo> all() const;
  // By PhAudioPluginInfo::key().
  std::optional<PhAudioPluginInfo> find(const std::string &key) const;
  // The files that did not let themselves be looked into.
  std::vector<std::string> refused() const;

  // Looks for what there is; into those that are new or, `again`, that were
  // refused.
  void look(std::vector<std::shared_ptr<PhAudioPluginFormat>> formats,
            bool again);
  // Goes on with it, without waiting. True when it is through with another
  // one.
  bool step();
  bool isLooking() const;
  // How many are still to be looked into.
  size_t left() const;
  // Forgets a format whose code goes.
  void drop(const std::string &format);

  // Around whatever runs a plugin's code for the first time: when the program
  // does not live to see the end of it, tookDown() says so the next time.
  class PH_API Mark {
  private:
    std::filesystem::path _file;

  public:
    Mark(const PhAudioPluginLibrary &library, const std::string &what);
    ~Mark();
    Mark(const Mark &) = delete;
    Mark &operator=(const Mark &) = delete;
  };
  // Whether opening the plugin of that key was the last thing the program did.
  bool tookDown(const std::string &key) const;
  void forgive(const std::string &key);
};
