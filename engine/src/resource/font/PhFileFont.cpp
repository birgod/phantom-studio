#include "PhFileFont.hpp"
#include "PhReflection.hpp"

void PhFileFont::setSourcePath(const std::string &path) {
  if (_sourcePath == path)
    return;
  _sourcePath = path;
  reloadFace();
}

const std::string &PhFileFont::getSourcePath() const { return _sourcePath; }

bool PhFileFont::loadSource(const std::string &path) {
  _sourcePath = path;
  return true;
}

PH_REGISTRATION {
  PhType<PhFileFont>("PhFileFont")
      .constructor<>()
      .base_class<PhFont>()
      .type_meta("extensions", "ttf otf")
      .type_meta("preload", false)
      .property("sourcePath", &PhFileFont::getSourcePath,
                &PhFileFont::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter", "Fonts (*.ttf *.otf)");
}
