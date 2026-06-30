#include "PhFileFontResource.hpp"
#include "PhReflection.hpp"

void PhFileFontResource::setSourcePath(const std::string &path) {
  if (_sourcePath == path)
    return;
  _sourcePath = path;
  reloadFace();
}

const std::string &PhFileFontResource::getSourcePath() const {
  return _sourcePath;
}

bool PhFileFontResource::loadSource(const std::string &path) {
  _sourcePath = path;
  return true;
}

PH_REGISTRATION {
  PhType<PhFileFontResource>("PhFileFontResource")
      .constructor<>()
      .base_class<PhFontResource>()
      .type_meta("extensions", "ttf otf")
      .type_meta("preload", false)
      .property("sourcePath", &PhFileFontResource::getSourcePath,
                &PhFileFontResource::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter", "Fonts (*.ttf *.otf)");
}
