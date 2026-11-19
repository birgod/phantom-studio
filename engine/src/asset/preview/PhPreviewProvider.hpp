#pragma once

#include "asset/PhAsset.hpp"
#include <reflection/PhApi.hpp>

#include <cstdint>
#include <memory>
#include <string>

class PhImage;

// Shared by every provider that renders 3D through the scene renderer: what
// changes their output is the renderer, not the provider, so they answer with
// one number. Bump it when the 3D preview render changes, or a cache written
// by an older build is served next to a live render that no longer matches --
// which is how it was found: a mesh's thumbnail was a month older than the
// orbit that replaced it the moment the mouse moved.
inline constexpr uint32_t kPh3dPreviewVersion = 2;

// Everything one family of asset types needs in order to be previewed.
//
// A thumbnail is just a preview at size N with no interaction, so both answers
// come from one object: `surface` names the viewer the editor should show, and
// `generate` renders the static image the browser and the property footer
// cache. Adding a previewable type is therefore one registration, not a
// provider plus a separate surface declaration that could silently disagree
// with it.
//
// Providers run on the preview worker thread and must be self-contained (no
// shared engine state) unless they opt into needsMainThread().
//
// A provider is bound to a reflected type (PhPreviewServer::registerProvider)
// and resolved through PhTypeChain, so binding a base type covers its
// subclasses and a plugin's binding for a derived type wins.
class PH_API PhPreviewProvider {
public:
  virtual ~PhPreviewProvider() = default;

  // Viewer the editor should show for this family ("image", "video", "audio",
  // "scene3d", "material", "media", ...). Empty falls back to the type's
  // type_meta("assetPreview"), then to the static image viewer.
  virtual std::string surface() const { return {}; }

  // Bumped when the rendering changes, so images cached by an older build are
  // regenerated instead of served stale.
  virtual uint32_t version() const { return 1; }

  // Main-thread providers touch shared engine state (e.g. resources owned by
  // the editor thread); their jobs drain in PhPreviewServer::update() on the
  // engine update loop instead of the worker.
  virtual bool needsMainThread() const { return false; }

  // Whether this provider previews `asset`. Asked of a provider chosen by the
  // asset's identity rather than its type (container subresources): one that
  // claims a type it cannot render leaves the footer at "Generating…" forever.
  virtual bool handles(const PhAsset &asset) const { return true; }

  // Static render. sourcePath is the asset's resolved data file; `size` is the
  // target box edge, for providers that rasterize directly at target
  // resolution. Returning null is valid: the family previews live only (a
  // webcam, a render target) and has no offline image.
  virtual std::shared_ptr<PhImage>
  generate(const PhAsset &asset, const std::string &sourcePath, int size) {
    return nullptr;
  }
};
