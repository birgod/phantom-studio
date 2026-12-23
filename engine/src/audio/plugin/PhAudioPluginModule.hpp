#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

/**
 * @brief The code of somebody's plugin, loaded
 *
 * From a file or, on macOS, a bundle. Loaded once however often it is asked
 * for, and unloaded when the last has let go of it.
 */
class PH_API PhAudioPluginModule {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  PhAudioPluginModule();

public:
  ~PhAudioPluginModule();
  PhAudioPluginModule(const PhAudioPluginModule &) = delete;
  PhAudioPluginModule &operator=(const PhAudioPluginModule &) = delete;

  // Null, and `why`.
  static std::shared_ptr<PhAudioPluginModule> load(const std::string &path,
                                                   std::string &why);

  // Null when it has none such.
  void *symbol(const char *name) const;
  const std::string &path() const;
  // As the system knows it: from dlopen(), or an HMODULE.
  void *handle() const;
  // The bundle it is (CFBundleRef); null where there are none.
  void *bundle() const;
};
