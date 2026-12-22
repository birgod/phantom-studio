#include "scene/3d/PhFileImporter3d.hpp"

#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

PhCodecRegistry<PhFileImporter3dInterface> &PhFileImporters3d() {
  static PhCodecRegistry<PhFileImporter3dInterface> registry(
      "FileImporter3dInterface");
  return registry;
}

PhFileImporter3dInterface *
PhFileImporter3dForExtension(std::string_view extension) {
  if (extension.starts_with('.'))
    extension.remove_prefix(1);
  std::string key(extension);
  key = PhString::toLower(key);
  if (key.empty())
    return nullptr;
  return PhFileImporters3d().findIf([&](const PhFileImporter3dInterface &each) {
    return std::ranges::find(each.extensions(), key) != each.extensions().end();
  });
}

PH_REGISTRATION {
  // Abstract: no constructor, so discovery skips the base itself.
  PhType<PhFileImporter3dInterface>("FileImporter3dInterface")
      .module("Scene3d")
      .typeMeta(PhMeta::Description,
                "Makes a whole file a scene subtree when it is dropped into "
                "a 3D scene (MJCF, URDF), chosen by its extension");
}
