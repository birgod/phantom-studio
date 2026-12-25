#include "PhEngineConfig.hpp"

#include "os/PhEnvironment.hpp"
#include "reflection/PhReflection.hpp"

#include <string_view>

namespace {

std::string variable(const char *name) {
  return PhEnvironment::get(name).value_or("");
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

constexpr std::string_view kSecretPrefix = "PH_SECRET_";

} // namespace

std::string PhEngineConfig::secretVariable(std::string_view secret) {
  std::string name(kSecretPrefix);
  for (const char c : secret)
    name += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A')
            : (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c
                                                               : '_';
  return name;
}

bool PhEngineConfig::addSecret(std::string_view given) {
  const size_t equals = given.find('=');
  if (equals == std::string_view::npos || equals == 0)
    return false;
  secrets[std::string(given.substr(0, equals))] =
      std::string(given.substr(equals + 1));
  return true;
}

std::optional<std::string>
PhEngineConfig::secret(const std::string &name) const {
  for (const std::string &key : {name, secretVariable(name)})
    if (const auto found = secrets.find(key); found != secrets.end())
      return found->second;
  return std::nullopt;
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
  config.machine = variable("PH_MACHINE");
  for (auto &[name, value] : PhEnvironment::all())
    if (name.starts_with(kSecretPrefix))
      config.secrets[std::move(name)] = std::move(value);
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
      .typeMeta(PhMeta::Description,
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
      .property("machine", &PhEngineConfig::machine)
      .meta(PhMeta::Description,
            "What this machine is called among those of the show, over its "
            "settings.")
      .property("application", &PhEngineConfig::application)
      .meta(PhMeta::Description,
            "What the exported application this run is, is called; empty in "
            "the editor and the runtime.")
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
