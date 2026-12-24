#include "resource/font/PhFileFontResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

void PhFileFontResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_sourcePath == shortened)
    return;
  _sourcePath = shortened;
  reloadFace();
}

const std::string &PhFileFontResource::sourcePath() const {
  return _sourcePath;
}

bool PhFileFontResource::loadSource(const std::string &path) {
  _sourcePath = PhFilePath::shorten(path);
  return true;
}

PH_REGISTRATION {
  PhType<PhFileFontResource>("FileFontResource")
      .module("Resource")
      .constructor<>()
      .base<PhFontResource>()
      .typeMeta(PhMeta::Extensions, "ttf otf")
      .typeMeta(PhMeta::PacksSource, true)
      .typeMeta(PhMeta::Preload, false)
      .property("sourcePath", &PhFileFontResource::sourcePath,
                &PhFileFontResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Fonts (*.ttf *.otf)");
}
