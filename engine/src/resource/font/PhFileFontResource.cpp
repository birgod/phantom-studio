#include "PhFileFontResource.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"

void PhFileFontResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_sourcePath == shortened)
    return;
  _sourcePath = shortened;
  reloadFace();
}

const std::string &PhFileFontResource::getSourcePath() const {
  return _sourcePath;
}

bool PhFileFontResource::loadSource(const std::string &path) {
  _sourcePath = PhFilePath::shorten(path);
  return true;
}

PH_REGISTRATION {
  PhType<PhFileFontResource>("PhFileFontResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhFontResource>()
      .type_meta("extensions", "ttf otf")
      .type_meta("preload", false)
      .property("sourcePath", &PhFileFontResource::getSourcePath,
                &PhFileFontResource::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter", "Fonts (*.ttf *.otf)");
}
