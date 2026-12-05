#include "PhEngineConfig.hpp"

#include "reflection/PhReflection.hpp"

#include <cstdlib>
#include <string_view>

#if defined(__APPLE__)
#include <crt_externs.h>
#elif !defined(_WIN32)
extern char **environ;
#endif

namespace {

std::string_view variable(const char *name) {
  const char *value = std::getenv(name);
  return value ? std::string_view(value) : std::string_view();
}

bool isOn(std::string_view value) { return !value.empty() && value != "0"; }

std::vector<std::string> list(std::string_view value) {
  std::vector<std::string> items;
  while (!value.empty()) {
    const size_t comma = value.find(',');
    auto piece = value.substr(0, comma);
    while (!piece.empty() && piece.front() == ' ')
      piece.remove_prefix(1);
    while (!piece.empty() && piece.back() == ' ')
      piece.remove_suffix(1);
    if (!piece.empty())
      items.emplace_back(piece);
    if (comma == std::string_view::npos)
      break;
    value.remove_prefix(comma + 1);
  }
  return items;
}

constexpr std::string_view kPasswordPrefix = "PH_DB_PASSWORD_";

char **environment() {
#if defined(__APPLE__)
  return *_NSGetEnviron();
#elif defined(_WIN32)
  return _environ;
#else
  return environ;
#endif
}

} // namespace

std::string PhEngineConfig::credentialVariable(std::string_view credential) {
  std::string name(kPasswordPrefix);
  for (const char c : credential)
    name += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A')
            : (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c
                                                               : '_';
  return name;
}

bool PhEngineConfig::addDatabasePassword(std::string_view given) {
  const size_t equals = given.find('=');
  if (equals == std::string_view::npos || equals == 0)
    return false;
  databasePasswords[std::string(given.substr(0, equals))] =
      std::string(given.substr(equals + 1));
  return true;
}

PhEngineConfig PhEngineConfig::fromEnvironment() {
  PhEngineConfig config;
  config.userDir = variable("PH_USER_DIR");
  config.safeMode = isOn(variable("PH_SAFE_MODE"));
  config.disabledPlugins = list(variable("PH_DISABLE_PLUGINS"));
  if (variable("PH_DISPLAY") == "off")
    config.display = PhEngineDisplay::Off;
  if (const auto gpu = variable("PH_GPU"); gpu == "required")
    config.gpu = PhEngineGpu::Required;
  else if (gpu == "off")
    config.gpu = PhEngineGpu::Off;
  config.gpuValidation = variable("PH_GPU_VALIDATION") == "1";
  config.sceneThreads = variable("PH_SCENE_THREADED") != "0";
  for (char **entry = environment(); entry && *entry; ++entry) {
    const std::string_view line(*entry);
    const size_t equals = line.find('=');
    if (line.starts_with(kPasswordPrefix) && equals != std::string_view::npos)
      config.databasePasswords[std::string(line.substr(0, equals))] =
          std::string(line.substr(equals + 1));
  }
  return config;
}

PH_REGISTRATION {
  PhEnum<PhEngineDisplay>("EngineDisplay")
      .module("Core")
      .value("Auto", PhEngineDisplay::Auto)
      .value("Off", PhEngineDisplay::Off);

  PhEnum<PhEngineGpu>("EngineGpu")
      .module("Core")
      .value("Required", PhEngineGpu::Required)
      .value("Optional", PhEngineGpu::Optional)
      .value("Off", PhEngineGpu::Off);

  PhType<PhEngineConfig>("EngineConfig")
      .module("Core")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "What the engine was started with: where this machine keeps "
                 "its settings, which plugins were held back, and whether "
                 "there is a display and a GPU.")
      .property("userDir", &PhEngineConfig::userDir)
      .meta(PhMeta::Description,
            "Settings, logs and cache of this machine; empty for the user's "
            "own.")
      .property("safeMode", &PhEngineConfig::safeMode)
      .meta(PhMeta::Description, "No plugins were loaded at all.")
      .property("disabledPlugins", &PhEngineConfig::disabledPlugins)
      .meta(PhMeta::Description, "Plugins held back for this run.")
      .property("display", &PhEngineConfig::display)
      .meta(PhMeta::Description,
            "Auto uses the machine's display, or none when it has none; Off "
            "never looks for one. Without a display, outputs show nowhere.")
      .property("gpu", &PhEngineConfig::gpu)
      .meta(PhMeta::Description,
            "Optional runs without a GPU when none can be had: scenes step "
            "and nothing draws.")
      .property("gpuValidation", &PhEngineConfig::gpuValidation)
      .meta(PhMeta::Description,
            "The graphics API's validation layer, for finding GPU misuse.")
      .property("sceneThreads", &PhEngineConfig::sceneThreads)
      .meta(PhMeta::Description,
            "Each open scene runs on a thread of its own; false steps them "
            "all from the engine's update.");
}
