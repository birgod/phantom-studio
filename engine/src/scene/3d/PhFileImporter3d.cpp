#include "scene/3d/PhFileImporter3d.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>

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
  std::ranges::transform(key, key.begin(),
                         [](unsigned char c) { return std::tolower(c); });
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
      .type_meta(PhMeta::Description,
                 "Makes a whole file a scene subtree when it is dropped into "
                 "a 3D scene (MJCF, URDF), chosen by its extension");
}
