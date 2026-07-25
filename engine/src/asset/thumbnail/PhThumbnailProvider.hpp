#pragma once

#include "PhAsset.hpp"
#include <PhApi.hpp>
#include <memory>
#include <string>

class PhImage;

// Generates a thumbnail image for one family of asset types. Providers run on
// the thumbnail worker thread and must be self-contained (no shared engine
// state). The returned image may be any size/format; the server fits it into
// the requested square and encodes the cache PNG.
//
// A provider is bound to a reflected type (PhThumbnailServer::registerProvider)
// and resolved through PhTypeChain, so binding a base type covers its
// subclasses and a plugin's binding for a derived type wins.
class PH_API PhThumbnailProvider {
public:
  virtual ~PhThumbnailProvider() = default;

  // Main-thread providers touch shared engine state (e.g. resources owned by
  // the editor thread); their jobs drain in PhThumbnailServer::update() on
  // the engine update loop instead of the worker.
  virtual bool needsMainThread() const { return false; }

  // sourcePath is the asset's resolved data file. `size` is the target box
  // edge, for providers that rasterize directly at target resolution.
  virtual std::shared_ptr<PhImage>
  generate(const PhAsset &asset, const std::string &sourcePath, int size) = 0;
};
