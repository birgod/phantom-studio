#include "scene/PhLaunchSettings.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

#include <algorithm>
#include <utility>

std::string PhLaunchSettings::sceneOptions() const {
  const auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  std::vector<std::pair<std::string, std::string>> byName;
  for (const std::string &file : assets->assetPathsOfType("Scene")) {
    if (!assets->isOffered(file))
      continue;
    const std::string path = PhFilePath::shorten(file);
    // By where it is in the project: two folders may have a Main each.
    std::string label = path;
    if (const size_t root = label.find("://"); root != std::string::npos)
      label.erase(0, root + 3);
    if (label.ends_with(".asset"))
      label.resize(label.size() - 6);
    byName.emplace_back(std::move(label), path);
  }
  std::ranges::sort(byName);
  std::string options;
  for (const auto &[label, path] : byName)
    options += (options.empty() ? "" : "\n") + path + "\t" + label;
  return options;
}

PH_REGISTRATION {
  PhType<PhLaunchSettings>("LaunchSettings")
      .module("Scene")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Project")
      .typeMeta(PhMeta::SettingsTitle, "Scenes at Launch")
      .typeMeta(PhMeta::Description,
                "What the project runs when it is started.")
      .property("scenes", &PhLaunchSettings::scenes)
      .meta(PhMeta::Widget, "asset")
      .meta(PhMeta::OptionsMethod, "sceneOptions")
      .meta(PhMeta::Description,
            "Scenes opened when the project starts (assets://Show.asset): by "
            "the runtime, and by the editor on top of the ones it was left "
            "with. Each plays if it was saved playing.")
      .method("sceneOptions", &PhLaunchSettings::sceneOptions)
      .meta(PhMeta::ReadOnly);
}
