#pragma once

#include "audio/plugin/PhAudioPluginInstance.hpp"
#include "audio/plugin/PhAudioPluginLibrary.hpp"
#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>

// What PhAudioPluginServer tells: another plugin was found, a format came or
// went, the looking is over.
struct PhAudioPluginsChanged {};

/**
 * @brief Runs instruments and effects made for other programs
 *
 * Plugins want to be spoken to on the main thread: they are opened, updated and
 * closed in update(), whoever has them and wherever that lives.
 */
class PH_API PhAudioPluginServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioPluginServer();
  ~PhAudioPluginServer() override;

  bool initialize() override;
  void finalize() override;
  void update();
  // Whether update() has something to do soon: a window is open, or plugins
  // are being looked for.
  bool isBusy() const;

  bool isMainThread() const;
  // Here and now on the main thread, and else in its next update.
  void onMainThread(std::function<void()> task);

  // Whether there is a format to look for plugins of.
  bool hasFormats() const;
  bool hasFormat(const std::string &name) const;
  const PhAudioPluginLibrary &library() const;
  // Looks for plugins, once for as long as the program runs; again when it is
  // `anew`. Main thread; it goes on in update().
  void look(bool anew = false);
  bool isLooking() const;
  // Opens it again though the program went down with it the last time.
  void forgive(const std::string &key);

  // Main thread. Null, and `why`, when it cannot be; `state` may be empty. The
  // server keeps it until nobody else does.
  std::shared_ptr<PhAudioPluginInstance> open(const std::string &key,
                                              std::span<const uint8_t> state,
                                              std::string &why);

  // Main thread.
  PhSignal<PhAudioPluginsChanged> &changed();
};
