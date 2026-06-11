#include "PhSystemFont.hpp"
#include "PhArchive.hpp"
#include "PhFile.hpp"
#include "PhFontSystem.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhTypeRegistry.hpp"

void PhSystemFont::setFamily(const std::string &family) {
  if (_family == family)
    return;
  _family = family;
  reloadFace();
}

const std::string &PhSystemFont::getFamily() const { return _family; }

void PhSystemFont::setStyle(const std::string &style) {
  if (_style == style)
    return;
  _style = style;
  reloadFace();
}

const std::string &PhSystemFont::getStyle() const { return _style; }

bool PhSystemFont::loadSource(const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return true; // freshly created asset — keep defaults

  bool ok = false;
  PhArchive node =
      PhArchive::parse(file.readAll(), PhArchive::Format::TOML, &ok);
  if (ok && node.isObject())
    PhReflectionArchive::load(this, PhTypeRegistry::getType<PhSystemFont>(),
                              node);
  return true;
}

std::string PhSystemFont::familyOptions() const {
  std::string out;
  for (const std::string &f : PhFontSystem::listFamilies()) {
    if (!out.empty())
      out += '\n';
    out += f;
  }
  return out;
}

std::string PhSystemFont::styleOptions() const {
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

std::string PhSystemFont::faceFile() const {
  if (_family.empty())
    return {};
  return PhFontSystem::resolve(_family, _style);
}

PH_REGISTRATION {
  PhType<PhSystemFont>("PhSystemFont")
      .constructor<>()
      .base_class<PhFont>()
      .method("familyOptions", &PhSystemFont::familyOptions)
      .method("styleOptions", &PhSystemFont::styleOptions)
      .property("family", &PhSystemFont::getFamily, &PhSystemFont::setFamily)
      .property_meta("options_method", "familyOptions")
      .property("style", &PhSystemFont::getStyle, &PhSystemFont::setStyle)
      .property_meta("options_method", "styleOptions");
}
