#include "render/PhLightMapBaker.hpp"

#include "core/PhColor.hpp"
#include "core/PhHash.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhAreaPicture.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

struct PhLightMapBaker::Impl {
  PhShadowAtlas depth;
  PhCookieAtlas cookies;
  PhAreaPicture surfaces;
  // Everything the maps in the atlas were rendered from: the geometry, every
  // viewpoint's matrix, and the atlas's own shape. Equal means the atlas still
  // holds exactly what a re-render would produce, so the pass is skipped.
  //
  // One signature for the whole atlas rather than one per tile, because a tile
  // can only be re-rendered by clearing, and a clear covers the whole
  // attachment. Partial invalidation is not expressible; all or nothing is.
  uint64_t signature = 0;
  bool valid = false;
};

PhLightMapBaker::PhLightMapBaker() : _impl(std::make_unique<Impl>()) {}
PhLightMapBaker::~PhLightMapBaker() = default;

uint32_t PhLightMapBaker::depthTilesPerSide() const {
  return _impl->depth.tilesPerSide();
}

void PhLightMapBaker::invalidate() {
  _impl->depth.invalidate();
  _impl->cookies.invalidate();
  _impl->surfaces.invalidate();
  _impl->valid = false;
}

void PhLightMapBaker::applyTo(PhFrameLighting &lighting) const {
  if (_impl->depth.isValid() && _impl->valid) {
    lighting.shadowAtlas = _impl->depth.depthTexture();
    lighting.shadowSampler = _impl->depth.sampler();
    lighting.shadowTexelSize =
        _impl->depth.size() > 0 ? 1.0f / static_cast<float>(_impl->depth.size())
                                : 0.0f;
    lighting.shadowTilesPerSide = _impl->depth.tilesPerSide();
  }
  if (_impl->cookies.isValid()) {
    lighting.cookieAtlas = _impl->cookies.texture();
    lighting.cookieSampler = _impl->cookies.sampler();
  }
}

void PhLightMapBaker::bake(PhGpuCommandBuffer &commandBuffer,
                           const std::vector<PhLightMapSource> &sources,
                           PhDepthDrawSink &geometry,
                           std::vector<PhLightMapPlacement> &out) {
  out.assign(sources.size(), PhLightMapPlacement());

  // Sized by the number of maps, not the number of sources: a source that
  // looks in every direction needs six of them.
  uint32_t maps = 0;
  for (const auto &source : sources)
    maps += static_cast<uint32_t>(source.depthViews.size());

  // Sized before anything is allocated, so a source's tile is stable for the
  // whole frame. With a shadow it is created even with no images at all: the
  // surface shaders declare the sampler unconditionally.
  // Of one image there is one tile, however many show it.
  std::set<std::tuple<PhGpuTexture *, bool, bool>> images;
  bool hasDecal = false;
  for (const auto &source : sources) {
    if (source.cookie)
      images.insert({source.cookie, source.isSurface, source.isRound});
    for (PhGpuTexture *detail : source.details)
      if (detail)
        images.insert({detail, false, false});
    hasDecal = hasDecal || source.isDecal;
  }
  const auto cookieCount = static_cast<uint32_t>(images.size());

  // A scene without a shadow may still have images.
  const bool depthReady = _impl->depth.beginFrame(maps);
  if (!depthReady) {
    _impl->valid = false;
    if (cookieCount == 0)
      return;
  }
  const bool cookiesReady = _impl->cookies.beginFrame(cookieCount, hasDecal);

  // One viewpoint's depth map: where it looks from and which tile it landed in.
  struct Request {
    PhMatrix4f viewProjection;
    uint32_t tile;
    uint32_t layers;
  };
  struct Blit {
    PhGpuTexture *source;
    uint32_t tile;
    bool isSurface;
    bool isRound;
  };
  std::vector<Request> requests;
  std::vector<Blit> blits;
  requests.reserve(maps);
  blits.reserve(cookieCount);
  std::map<std::tuple<PhGpuTexture *, bool, bool>, uint32_t> placed;
  const auto placeImage = [&](PhGpuTexture *image, bool isSurface, bool isRound,
                              PhVector3f &into) {
    const auto key = std::tuple(image, isSurface, isRound);
    auto at = placed.find(key);
    if (at == placed.end()) {
      uint32_t tile = 0;
      if (!_impl->cookies.allocateTile(tile))
        return false;
      at = placed.emplace(key, tile).first;
      blits.push_back({image, tile, isSurface, isRound});
    }
    _impl->cookies.tileUvRect(at->second, into.x(), into.y(), into.z());
    return true;
  };

  // Placements are recomputed every call and only the rasterization is cached,
  // so the tiles a view reads are always this call's, whether or not anything
  // was drawn into them.
  for (size_t i = 0; i < sources.size(); ++i) {
    const PhLightMapSource &source = sources[i];
    PhLightMapPlacement &placement = out[i];

    // The views are allocated back to back, so shading finds face k by
    // advancing k tiles from the first -- no need to carry six rectangles.
    for (size_t face = 0; depthReady && face < source.depthViews.size();
         ++face) {
      uint32_t tile = 0;
      if (!_impl->depth.allocateTile(tile))
        break;
      if (face == 0) {
        placement.hasDepth = true;
        placement.depthView = source.depthViews[0];
        _impl->depth.tileUvRect(tile, placement.depthTile.x(),
                                placement.depthTile.y(),
                                placement.depthTile.z());
      }
      requests.push_back({source.depthViews[face], tile, source.layers});
    }

    if (!cookiesReady)
      continue;
    if (source.cookie && placeImage(source.cookie, source.isSurface,
                                    source.isRound, placement.cookieTile)) {
      placement.hasCookie = true;
      // The atlas is a float texture, so either kind of picture goes in as it
      // is; shading decodes the ones that are a signal.
      // A surface's is made light on the way.
      placement.cookieLinear =
          source.isSurface || phHoldsLinearLight(source.cookie->format());
    }
    for (size_t k = 0; k < source.details.size(); ++k)
      if (source.details[k])
        placeImage(source.details[k], false, false, placement.detailTiles[k]);
  }

  // The images go in every frame: a source can be projecting a video or a live
  // camera, and there is no cheap way to ask a texture whether its pixels
  // changed. A blit of a handful of tiles is not worth a cache that could be
  // wrong.
  bool firstBlit = true;
  for (const auto &blit : blits) {
    int x = 0;
    int y = 0;
    int tileSize = 0;
    _impl->cookies.tileViewport(blit.tile, x, y, tileSize);
    if (blit.isSurface) {
      if (_impl->surfaces.draw(commandBuffer, *blit.source,
                               *_impl->cookies.texture(), x, y, tileSize,
                               blit.isRound, firstBlit))
        firstBlit = false;
      continue;
    }
    commandBuffer.blitTexture(*blit.source, *_impl->cookies.texture(), x, y,
                              tileSize, tileSize, PhColor::Transparent, 0, 0, 0,
                              0, firstBlit);
    firstBlit = false;
  }
  if (hasDecal && !firstBlit)
    commandBuffer.generateMipmaps(*_impl->cookies.texture());

  if (requests.empty()) {
    _impl->valid = false;
    return;
  }

  // A map is a function of the geometry in front of the viewpoint and of the
  // viewpoint's own matrix, and of nothing else: not the viewing camera, not
  // time. Hash all of them together with the atlas's shape -- growing it builds
  // a new texture and loses everything in it.
  uint64_t signature = 0;
  PhHash::combine(signature, _impl->depth.tileCapacity());
  // Mostly the same layers for all of them, and it walks the whole scene.
  std::map<uint32_t, uint64_t> geometries;
  for (const auto &request : requests) {
    const auto [seen, isNew] = geometries.try_emplace(request.layers);
    if (isNew)
      seen->second = geometry.geometrySignature(request.layers);
    PhHash::combine(signature, seen->second);
    PhHash::combineFloats(signature, request.viewProjection.data(), 16);
    PhHash::combine(signature, request.tile);
  }

  if (_impl->valid && signature == _impl->signature)
    return;

  bool first = true;
  for (const auto &request : requests) {
    int x = 0;
    int y = 0;
    int tileSize = 0;
    _impl->depth.tileViewport(request.tile, x, y, tileSize);

    PhGpuColorTargetInfo colorInfo;
    colorInfo.texture = _impl->depth.colorTexture();
    colorInfo.clear = first;
    colorInfo.store = false;

    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = _impl->depth.depthTexture();
    depthInfo.clearDepth = 1.0f;
    // Only the first pass clears: the others would wipe the maps already in the
    // atlas, since a clear covers the whole attachment and not the viewport.
    depthInfo.clearDepthEnabled = first;
    depthInfo.storeDepth = true;
    first = false;

    if (!commandBuffer.beginRenderPass(&colorInfo, 1, &depthInfo))
      continue;

    PhGpuViewport viewport;
    viewport.x = static_cast<float>(x);
    viewport.y = static_cast<float>(y);
    viewport.w = static_cast<float>(tileSize);
    viewport.h = static_cast<float>(tileSize);
    commandBuffer.setViewport(viewport);

    PhGpuScissor scissor;
    scissor.x = x;
    scissor.y = y;
    scissor.w = tileSize;
    scissor.h = tileSize;
    commandBuffer.setScissor(scissor);

    geometry.drawDepth(commandBuffer, request.viewProjection, request.layers,
                       tileSize);
    commandBuffer.endRenderPass();
  }

  _impl->signature = signature;
  _impl->valid = true;
}
