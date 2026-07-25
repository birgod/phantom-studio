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
      .type_meta(PhMeta::Extensions, "ttf otf")
      .type_meta(PhMeta::Preload, false)
      .property("sourcePath", &PhFileFontResource::getSourcePath,
                &PhFileFontResource::setSourcePath)
      .property_meta(PhMeta::Widget, "path")
      .property_meta(PhMeta::PathFilter, "Fonts (*.ttf *.otf)");
}
