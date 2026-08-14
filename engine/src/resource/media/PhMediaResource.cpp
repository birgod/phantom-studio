#include "PhMediaResource.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  // Abstract, so no constructor: the registration exists so consumers can
  // declare "a reference to any media input" and have the picker offer the
  // four. Nothing here is a media resource by accident.
  //
  // The preview surface is declared here for the same reason the texture is one
  // type: showing a media input means opening its source and drawing the frames
  // it produces, which is the same work whichever of the four it is. A camera,
  // a stream and a card had no preview at all while each was expected to
  // declare its own. A derived type that has something better to show overrides
  // this -- a movie has a poster frame and a playhead, so it does.
  PhType<PhMediaResource>("MediaResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Media")
      .type_meta(PhMeta::AssetKind, "media")
      .type_meta(PhMeta::AssetPreview, "media");
}
