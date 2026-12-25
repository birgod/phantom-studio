#include "scene/3d/PhSceneExporter3d.hpp"

#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

PhCodecRegistry<PhSceneExporter3dInterface> &PhSceneExporters3d() {
  static PhCodecRegistry<PhSceneExporter3dInterface> registry(
      "SceneExporter3dInterface");
  return registry;
}

PhSceneExporter3dInterface *
PhSceneExporter3dForExtension(std::string_view extension) {
  if (extension.starts_with('.'))
    extension.remove_prefix(1);
  const std::string key = PhString::toLower(std::string(extension));
  if (key.empty())
    return nullptr;
  return PhSceneExporters3d().findIf(
      [&](const PhSceneExporter3dInterface &each) {
        return std::ranges::count(each.extensions(), key) > 0;
      });
}

PH_REGISTRATION {
  // Abstract: no constructor, so discovery skips the base itself.
  PhType<PhSceneExporter3dInterface>("SceneExporter3dInterface")
      .module("Scene3d")
      .typeMeta(PhMeta::Description,
                "Writes a 3D scene, or a part of one, to a file other "
                "programs open (USD), chosen by its extension");
}
