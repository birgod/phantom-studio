#include "resource/font/PhSystemFontResource.hpp"

#include "font/PhFontSystem.hpp"
#include "reflection/PhReflection.hpp"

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
  PhType<PhSystemFontResource>("SystemFontResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhFontResource>()
      .method("familyOptions", &PhSystemFontResource::familyOptions)
      .method("styleOptions", &PhSystemFontResource::styleOptions)
      .property("family", &PhSystemFontResource::getFamily,
                &PhSystemFontResource::setFamily)
      .meta("options_method", "familyOptions")
      .property("style", &PhSystemFontResource::getStyle,
                &PhSystemFontResource::setStyle)
      .meta("options_method", "styleOptions");
}
