#pragma once

#include "audio/plugin/PhAudioPlugin.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief Looks into audio plugins in a process of its own
 *
 * One that ends that process, or never comes back, costs this program nothing.
 * The process is PhantomRuntime, which lies beside every program of ours. It
 * is started once for a format and goes from one plugin to the next, until one
 * takes it down.
 *
 * On one thread, which never waits: poll() says when there is something.
 */
class PH_API PhAudioPluginLooker {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  struct Found {
    // False when the process ended over it, or had to be ended.
    bool survived = true;
    std::vector<PhAudioPluginInfo> plugins; // without their format and path
    std::string why;                        // it did not survive
  };

  // `bundle` is the plugin of ours that brings the format; `folder` is for what
  // the process keeps, apart from what this one does.
  PhAudioPluginLooker(std::string format, std::string bundle,
                      std::filesystem::path folder,
                      std::string program = defaultProgram());
  ~PhAudioPluginLooker();
  PhAudioPluginLooker(const PhAudioPluginLooker &) = delete;
  PhAudioPluginLooker &operator=(const PhAudioPluginLooker &) = delete;

  const std::string &format() const;
  // How long a plugin may take.
  void setPatience(std::chrono::milliseconds patience);

  // Into this one next. One at a time.
  void look(const std::string &path);
  // What there was to find, once; nothing while it is at it.
  std::optional<Found> poll();
  // There is no such process to be had, or it cannot read the format: it stays
  // so, and what it was to look into is still to be looked into.
  bool isUnable() const;

  // PhantomRuntime, beside this program.
  static std::string defaultProgram();
  // The arguments that make it one.
  static constexpr const char *kFlag = "--look-into-audio-plugins";
  // The process itself: answers until nobody asks any more, and gives its exit
  // code. `bundle` and `folder` as above.
  static int serve(const std::string &bundle, const std::string &folder);
};
