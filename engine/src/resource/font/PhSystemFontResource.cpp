#include "PhSystemFontResource.hpp"
#include "PhArchive.hpp"
#include "PhFile.hpp"
#include "PhFontSystem.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhTypeRegistry.hpp"

void PhSystemFontResource::setFamily(const std::string &family) {
  if (_family == family)
    return;
  _family = family;
  reloadFace();
}

const std::string &PhSystemFontResource::getFamily() const { return _family; }

void PhSystemFontResource::setStyle(const std::string &style) {
  if (_style == style)
    return;
  _style = style;
  reloadFace();
}

const std::string &PhSystemFontResource::getStyle() const { return _style; }

bool PhSystemFontResource::loadSource(const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return true; // freshly created asset — keep defaults

  bool ok = false;
  PhArchive node =
      PhArchive::parse(file.readAll(), PhArchive::Format::TOML, &ok);
  if (ok && node.isObject())
    PhReflectionArchive::load(
        this, PhTypeRegistry::getType<PhSystemFontResource>(), node);
  return true;
}

std::string PhSystemFontResource::familyOptions() const {
  std::string out;
  for (const std::string &f : PhFontSystem::listFamilies()) {
    if (!out.empty())
      out += '\n';
    out += f;
  }
  return out;
}

std::string PhSystemFontResource::styleOptions() const {
  std::string out;
  for (const PhFontFaceInfo &f : PhFontSystem::listFonts()) {
    if (f.family != _family)
      continue;
    if (!out.empty())
      out += '\n';
    out += f.style;
  }
  return out;
}

std::string PhSystemFontResource::faceFile() const {
  if (_family.empty())
    return {};
  return PhFontSystem::resolve(_family, _style);
}

PH_REGISTRATION {
  PhType<PhSystemFontResource>("PhSystemFontResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhFontResource>()
      .method("familyOptions", &PhSystemFontResource::familyOptions)
      .method("styleOptions", &PhSystemFontResource::styleOptions)
      .property("family", &PhSystemFontResource::getFamily,
                &PhSystemFontResource::setFamily)
      .property_meta("options_method", "familyOptions")
      .property("style", &PhSystemFontResource::getStyle,
                &PhSystemFontResource::setStyle)
      .property_meta("options_method", "styleOptions");
}
