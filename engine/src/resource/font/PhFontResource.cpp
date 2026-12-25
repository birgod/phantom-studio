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
  face->open(faceFile(), faceIndex());
  _face.set(std::move(face));
  incrementVersion();
}

// Abstract: no constructor — never offered in asset menus; concrete faces come
// from PhFileFontResource / PhSystemFontResource.
PH_REGISTRATION {
  PhType<PhFontResource>("FontResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::AssetKind, "font")
      .typeMeta(PhMeta::AssetPreview, "font")
      .typeMeta(PhMeta::AssetIcon, "typography")
      .typeMeta(PhMeta::AssetColor, "#d7ba7d")
      .readOnlyProperty("faceReady", &PhFontResource::isFaceReady);
}
