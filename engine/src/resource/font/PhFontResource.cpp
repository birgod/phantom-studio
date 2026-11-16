#include "resource/font/PhFontResource.hpp"

#include "reflection/PhReflection.hpp"

void PhFontResource::onLoad() {
  if (!_face.isReady())
    _face.open(faceFile());
}

void PhFontResource::onUnload() { _face.close(); }

void PhFontResource::reloadFace() { _face.open(faceFile()); }

// Abstract: no constructor — never offered in asset menus; concrete faces come
// from PhFileFontResource / PhSystemFontResource.
PH_REGISTRATION {
  PhType<PhFontResource>("FontResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Text")
      .type_meta(PhMeta::AssetKind, "font")
      .type_meta(PhMeta::AssetPreview, "font")
      .type_meta(PhMeta::AssetIcon, "typography")
      .type_meta(PhMeta::AssetColor, "#d7ba7d")
      .readonly_property("faceReady", &PhFontResource::isFaceReady);
}
