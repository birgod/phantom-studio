#include "resource/font/PhFontResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PhFontResource::PhFontResource()
    : _face(std::make_shared<const PhFontFace>()) {}

void PhFontResource::onLoad() {
  if (!isFaceReady())
    reloadFace();
}

void PhFontResource::onUnload() {
  _face.set(std::make_shared<const PhFontFace>());
}

void PhFontResource::reloadFace() {
  auto face = std::make_shared<PhFontFace>();
  face->open(faceFile());
  _face.set(std::move(face));
  incrementVersion();
}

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
