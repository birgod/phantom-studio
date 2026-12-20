#include "resource/media/PhMediaResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  // Abstract, so no constructor. The preview is the playback's frames; a movie
  // overrides it with a poster frame and a playhead.
  PhType<PhMediaResource>("MediaResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::AssetKind, "media")
      .typeMeta(PhMeta::AssetPreview, "media");
}
