#pragma once

#include <PhApi.hpp>
#include <memory>
#include <string>

class PhImage;
struct PhAsset;

// Generates a thumbnail image for one family of asset types. Providers run on
// the thumbnail worker thread and must be self-contained (no shared engine
// state). The returned image may be any size/format; the server fits it into
// the requested square and encodes the cache PNG.
class PH_API PhThumbnailProvider {
public:
  virtual ~PhThumbnailProvider() = default;

  virtual bool canHandle(const std::string &typeName) const = 0;

  // sourcePath is the asset's resolved data file. `size` is the target box
  // edge, for providers that rasterize directly at target resolution.
  virtual std::shared_ptr<PhImage>
  generate(const PhAsset &asset, const std::string &sourcePath, int size) = 0;
};
