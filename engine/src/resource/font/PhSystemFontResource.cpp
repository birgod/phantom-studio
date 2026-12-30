#include "resource/font/PhSystemFontResource.hpp"

#include "font/PhFontSystem.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"

#include <memory>

void PhSystemFontResource::setFamily(const std::string &family) {
  if (_family == family)
    return;
  _family = family;
  reloadFace();
}

const std::string &PhSystemFontResource::family() const { return _family; }

void PhSystemFontResource::setStyle(const std::string &style) {
  if (_style == style)
    return;
  _style = style;
  reloadFace();
}

const std::string &PhSystemFontResource::style() const { return _style; }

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
int PhSystemFontResource::faceIndex() const {
  const auto face = PhFontSystem::faceFor(_family, _style);
  return face ? face->index : 0;
}

bool PhSystemFontResource::followInstalled() {
  // One that is not open yet finds its face when it is.
  const auto open = face();
  if (!open->isReady() ||
      (open->file() == faceFile() && open->index() == faceIndex()))
    return false;
  reloadFace();
  return true;
}

void phFollowInstalledFonts(PhResourceServer &resources) {
  for (const std::string &id : resources.createdIds())
    if (const auto font = std::dynamic_pointer_cast<PhSystemFontResource>(
            resources.findById(id));
        font && font->followInstalled())
      resources.queueEdited(*font);
}

PH_REGISTRATION {
  PhType<PhSystemFontResource>("SystemFontResource")
      .module("Resource")
      .constructor<>()
      .base<PhFontResource>()
      .method("familyOptions", &PhSystemFontResource::familyOptions)
      .method("styleOptions", &PhSystemFontResource::styleOptions)
      .property("family", &PhSystemFontResource::family,
                &PhSystemFontResource::setFamily)
      .meta(PhMeta::OptionsMethod, "familyOptions")
      .property("style", &PhSystemFontResource::style,
                &PhSystemFontResource::setStyle)
      .meta(PhMeta::OptionsMethod, "styleOptions");
}
