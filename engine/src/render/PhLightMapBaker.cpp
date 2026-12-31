#include "render/PhLightMapBaker.hpp"

#include "PhEngine.hpp"
#include "core/PhColor.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhAreaPicture.hpp"
#include "render/PhMeshDepth.hpp"

#include <algorithm>
#include <bit>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace {

// Less than this is drawn as soon as a map that is kept is put back. In
// triangles; a draw is worth some of them.
constexpr size_t kWorthKeeping = 100'000;
constexpr size_t kTrianglesPerDraw = 500;
// What did not change for as many changes of its map stands still again.
constexpr uint64_t kSettled = 120;

size_t weightOf(const PhDepthCaster &caster) {
  return caster.triangles + kTrianglesPerDraw;
}

// Pipelines over a whole tile, for the whole process; dropped at device
// teardown, which they outlive.
struct TilePipelines {
  std::unique_ptr<PhGpuShader> wipeShader, putShader;
  // Makes it empty, and as the map kept of it is.
  std::unique_ptr<PhGpuPipeline> wipe, put;
  PhGpuServer *teardownServer = nullptr;
};

TilePipelines &tilePipelines() {
  static TilePipelines cache;
  return cache;
}

bool ensure(TilePipelines &cache) {
  if (cache.wipe && cache.put)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] { tilePipelines() = {}; });
  }
  const auto make = [&](const char *fragment, uint32_t samplers,
                        std::unique_ptr<PhGpuShader> &shader,
                        std::unique_ptr<PhGpuPipeline> &pipeline) {
    shader = server->device()->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(fragment))
      return false;
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(samplers);
    shader->setFragmentUniformBufferCount(0);
    if (!shader->create() || !shader->isValid())
      return false;
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    phLeaveMark(desc);
    desc.depthTestEnable = true;
    desc.depthWriteEnable = true;
    desc.depthCompareOp = PhGpuCompareOp::Always;
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
    pipeline = server->device()->newPipeline();
    pipeline->setDescriptor(desc);
    if (pipeline->create())
      return true;
    pipeline.reset();
    return false;
  };
  if (make("exe://shader/depth_wipe.frag.spv", 0, cache.wipeShader,
           cache.wipe) &&
      make("exe://shader/depth_put.frag.spv", 1, cache.putShader, cache.put))
    return true;
  PH_LOG_ERROR("PhLightMapBaker: tile pipelines create failed");
  return false;
}

// What a square of the atlas holds: one viewpoint's map.
struct Tile {
  PhMatrix4f viewProjection;
  uint32_t layers = 0;
  std::vector<PhDepthCaster> casters;

  // What is in the map kept of it, signatures by id; empty for none.
  std::unordered_map<uint64_t, uint64_t> kept;
  // How often it changed, and at which of those what changed of late did.
  uint64_t changes = 0;
  std::unordered_map<uint64_t, uint64_t> changedAt;

  bool settled(uint64_t id) const {
    const auto at = changedAt.find(id);
    return at == changedAt.end() || changes - at->second > kSettled;
  }
};

bool sameBits(const PhMatrix4f &a, const PhMatrix4f &b) {
  return std::equal(a.data(), a.data() + 16, b.data(), [](float x, float y) {
    return std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(y);
  });
}

// Notes in `tile` which of `now` are other than it has, or gone; false for
// none.
bool noteChanges(Tile &tile, const std::vector<PhDepthCaster> &now) {
  const auto isSame = [](const PhDepthCaster &a, const PhDepthCaster &b) {
    return a.id == b.id && a.signature == b.signature;
  };
  if (std::ranges::equal(tile.casters, now, isSame))
    return false;
  std::unordered_map<uint64_t, uint64_t> before;
  before.reserve(tile.casters.size());
  for (const PhDepthCaster &each : tile.casters)
    before.emplace(each.id, each.signature);
  ++tile.changes;
  bool any = false;
  for (const PhDepthCaster &each : now) {
    const auto was = before.find(each.id);
    if (was == before.end() || was->second != each.signature) {
      tile.changedAt[each.id] = tile.changes;
      any = true;
    }
    if (was != before.end())
      before.erase(was);
  }
  for (const auto &[gone, signature] : before)
    tile.changedAt.erase(gone);
  return any || !before.empty();
}

} // namespace

namespace {

struct Square {
  int x = 0;
  int y = 0;
  int size = 0;
  auto operator<=>(const Square &) const = default;

  bool overlaps(const Square &other) const {
    return x < other.x + other.size && other.x < x + size &&
           y < other.y + other.size && other.y < y + size;
  }
};

} // namespace

struct PhLightMapBaker::Impl {
  PhShadowAtlas depth;
  PhCookieAtlas cookies;
  PhAreaPicture surfaces;
  PhParticleShadows particles;
  // By their place in the atlas, all of whose maps go when it is made anew. No
  // two of them lie over each other.
  std::map<Square, Tile> tiles;
  int tilesOf = 0; // PhShadowAtlas::size
  bool valid = false;

  // Of the last bake, by source: where its maps are and of what layers.
  struct Room {
    PhShadowAtlas::Place place;
    int maps = 0;
    uint32_t layers = 0;
  };
  std::vector<Room> rooms;
  Square squareOf(const Room &room, int map) const {
    const int across = PhLightMapBaker::mapsAcross(room.maps);
    return {room.place.x + map % across * room.place.size,
            room.place.y + map / across * room.place.size, room.place.size};
  }

  // One viewpoint's depth map: where it looks from and where it is.
  struct Request {
    PhMatrix4f viewProjection;
    Square square;
    uint32_t layers;
  };
  // Draws those that are not in the atlas already.
  bool refresh(PhGpuCommandBuffer &commands, std::span<const Request> requests,
               PhDepthDrawSink &geometry);

  // What is to be done to a tile of a depth texture: made empty, or as the map
  // kept of it, and `casters` drawn over that.
  struct Job {
    Square tile;
    bool fromKept = false;
    std::vector<PhDepthCaster> casters;
  };
  bool draw(PhGpuCommandBuffer &commands, PhGpuTexture &into,
            const std::vector<Job> &jobs, bool isAllNew,
            PhDepthDrawSink &geometry);
};

// The tiles that are not in `jobs` stay as they are, unless `isAllNew`: then
// there is nothing in them.
bool PhLightMapBaker::Impl::draw(PhGpuCommandBuffer &commands,
                                 PhGpuTexture &into,
                                 const std::vector<Job> &jobs, bool isAllNew,
                                 PhDepthDrawSink &geometry) {
  TilePipelines &pipelines = tilePipelines();
  if (!isAllNew && !ensure(pipelines))
    return false;
  PhGpuColorTargetInfo color;
  color.texture = depth.colorTexture();
  color.store = false;
  PhGpuDepthStencilTargetInfo map;
  map.texture = &into;
  map.clearDepth = 1.0f;
  map.clearDepthEnabled = isAllNew;
  if (!commands.beginRenderPass(&color, 1, &map))
    return false;
  for (const Job &job : jobs) {
    const auto [x, y, size] = job.tile;
    commands.setScissor({x, y, size, size});
    if (job.fromKept) {
      // Where its texels are is where they go: over all of the atlas.
      PhGpuViewport whole;
      whole.w = whole.h = static_cast<float>(depth.size());
      commands.setViewport(whole);
      commands.bindGraphicsPipeline(*pipelines.put);
      commands.bindFragmentSampler(0, *depth.keptTexture(), *depth.sampler());
      commands.draw(3);
    }
    PhGpuViewport viewport;
    viewport.x = static_cast<float>(x);
    viewport.y = static_cast<float>(y);
    viewport.w = viewport.h = static_cast<float>(size);
    commands.setViewport(viewport);
    if (!job.fromKept && !isAllNew) {
      commands.bindGraphicsPipeline(*pipelines.wipe);
      commands.draw(3);
    }
    if (!job.casters.empty())
      geometry.drawDepth(commands, tiles.at(job.tile).viewProjection, size,
                         job.casters);
  }
  commands.endRenderPass();
  return true;
}

PhLightMapBaker::PhLightMapBaker() : _impl(std::make_unique<Impl>()) {}
PhLightMapBaker::~PhLightMapBaker() = default;

void PhLightMapBaker::invalidate() {
  _impl->depth.invalidate();
  _impl->cookies.invalidate();
  _impl->surfaces.invalidate();
  _impl->particles.invalidate();
  _impl->tiles.clear();
  _impl->rooms.clear();
  _impl->valid = false;
}

void PhLightMapBaker::applyTo(PhFrameLighting &lighting) const {
  if (_impl->depth.isValid() && _impl->valid) {
    lighting.shadowAtlas = _impl->depth.depthTexture();
    lighting.shadowSampler = _impl->depth.sampler();
    lighting.shadowTexelSize =
        _impl->depth.size() > 0 ? 1.0f / static_cast<float>(_impl->depth.size())
                                : 0.0f;
  }
  if (_impl->cookies.isValid()) {
    lighting.cookieAtlas = _impl->cookies.texture();
    lighting.cookieSampler = _impl->cookies.sampler();
  }
}

void PhLightMapBaker::bake(PhGpuCommandBuffer &commandBuffer,
                           const std::vector<PhLightMapSource> &sources,
                           PhDepthDrawSink &geometry,
                           std::vector<PhLightMapPlacement> &out,
                           std::span<const PhSmokeCaster> smokes,
                           std::span<const PhParticleCaster> particles) {
  out.assign(sources.size(), PhLightMapPlacement());

  std::vector<PhShadowAtlas::Block> blocks;
  blocks.reserve(sources.size());
  for (const auto &source : sources) {
    const int maps = source.cascades > 0
                         ? source.cascades
                         : static_cast<int>(source.depthViews.size());
    const int across = maps > 0 ? mapsAcross(maps) : 0;
    blocks.push_back({across, across > 0 ? (maps + across - 1) / across : 0,
                      source.depthSize});
  }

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
  // What smoke is in the way of which source, and where it begins and ends. It
  // is kept with the images, whose texture every surface already reads.
  struct Smoke {
    size_t source;
    std::vector<const PhSmokeCaster *> casters;
    PhVector2f reach;
  };
  std::vector<Smoke> smoky;
  for (size_t i = 0; i < sources.size(); ++i) {
    if (!sources[i].throughSmoke || sources[i].depthViews.empty())
      continue;
    Smoke smoke{i, {}, PhVector2f(0.0f, 0.0f)};
    for (const PhSmokeCaster &caster : smokes) {
      if ((caster.layers & sources[i].layers) == 0)
        continue;
      const auto reach = phSmokeReach(*sources[i].throughSmoke, caster);
      if (!reach)
        continue;
      smoke.reach = smoke.casters.empty()
                        ? *reach
                        : PhVector2f(std::min(smoke.reach.x(), reach->x()),
                                     std::max(smoke.reach.y(), reach->y()));
      smoke.casters.push_back(&caster);
    }
    if (!smoke.casters.empty())
      smoky.push_back(std::move(smoke));
  }
  // Of particles nobody here knows where they are.
  std::vector<size_t> dusty;
  const auto isOver = [](const PhLightMapSource &source,
                         const PhParticleCaster &caster) {
    return (caster.layers & source.layers) != 0;
  };
  for (size_t i = 0; i < sources.size(); ++i)
    if (sources[i].throughSmoke && !sources[i].depthViews.empty() &&
        std::ranges::any_of(particles, [&](const PhParticleCaster &each) {
          return isOver(sources[i], each);
        }))
      dusty.push_back(i);
  const auto cookieCount =
      static_cast<uint32_t>(images.size() + smoky.size() + dusty.size());

  // A scene without a shadow may still have images.
  std::vector<PhShadowAtlas::Place> places;
  const bool depthReady = _impl->depth.place(blocks, places);
  _impl->rooms.clear();
  if (!depthReady) {
    _impl->tiles.clear();
    _impl->valid = false;
    if (cookieCount == 0)
      return;
  }
  const bool cookiesReady = _impl->cookies.beginFrame(cookieCount, hasDecal);

  struct Blit {
    PhGpuTexture *source;
    uint32_t tile;
    bool isSurface;
    bool isRound;
  };
  std::vector<Impl::Request> requests;
  std::vector<Blit> blits;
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

    const PhShadowAtlas::Place &place = places[i];
    const auto views = static_cast<int>(source.depthViews.size());
    Impl::Room room{place, source.cascades > 0 ? source.cascades : views,
                    source.layers};
    if (depthReady && place.size > 0 && views > 0) {
      const auto whole = static_cast<float>(_impl->depth.size());
      placement.hasDepth = true;
      placement.depthView = source.depthViews[0];
      placement.depthSize = place.size;
      placement.depthTile = PhVector3f(static_cast<float>(place.x) / whole,
                                       static_cast<float>(place.y) / whole,
                                       static_cast<float>(place.size) / whole);
      for (int face = 0; source.cascades <= 0 && face < views; ++face)
        requests.push_back({source.depthViews[static_cast<size_t>(face)],
                            _impl->squareOf(room, face), source.layers});
    } else {
      room.maps = 0;
    }
    _impl->rooms.push_back(room);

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

  // Of such a tile, which has a view for each of a source's depth maps: smoke
  // and dust have no sharp edges, and a part of it is enough for each.
  const auto acrossOf = [](const PhLightMapSource &source) {
    return source.depthViews.size() > 1 ? 3 : 2;
  };
  const auto partOf = [&](uint32_t tile, int across, size_t face) {
    int x = 0;
    int y = 0;
    int tileSize = 0;
    _impl->cookies.tileViewport(tile, x, y, tileSize);
    const int edge = tileSize / across;
    PhGpuScissor part;
    part.x = x + static_cast<int>(face) % across * edge;
    part.y = y + static_cast<int>(face) / across * edge;
    part.w = part.h = edge;
    return part;
  };
  const auto place = [&](uint32_t tile, int across, PhSmokeTile &into) {
    const int edge = partOf(tile, across, 0).w;
    _impl->cookies.tileUvRect(tile, into.place.x(), into.place.y(),
                              into.place.z());
    // Not a third of the tile, which is no whole number of pixels.
    into.place.z() *=
        static_cast<float>(edge) / static_cast<float>(PhCookieAtlas::TileSize);
    into.across = across;
    into.inset = 0.5f / static_cast<float>(edge);
  };

  // After those, which are more to be missed when there is no room for all.
  bool isOpen = false;
  for (const Smoke &smoke : smoky) {
    const PhLightMapSource &source = sources[smoke.source];
    PhLightMapPlacement &placement = out[smoke.source];
    uint32_t tile = 0;
    if (!cookiesReady || !placement.hasDepth ||
        !_impl->cookies.allocateTile(tile))
      continue;
    if (!isOpen) {
      PhGpuColorTargetInfo color;
      color.texture = _impl->cookies.texture();
      color.clearColor = PhColor::Transparent;
      color.clear = firstBlit;
      color.store = true;
      if (!commandBuffer.beginRenderPass(&color, 1, nullptr))
        break;
      isOpen = true;
    }
    const int across = acrossOf(source);
    bool isDrawn = true;
    for (size_t face = 0; face < source.depthViews.size(); ++face) {
      const PhGpuScissor scissor = partOf(tile, across, face);
      commandBuffer.setScissor(scissor);
      PhGpuViewport viewport;
      viewport.x = static_cast<float>(scissor.x);
      viewport.y = static_cast<float>(scissor.y);
      viewport.w = viewport.h = static_cast<float>(scissor.w);
      commandBuffer.setViewport(viewport);
      for (const PhSmokeCaster *caster : smoke.casters)
        isDrawn =
            phDrawSmokeShadow(commandBuffer, *caster, *source.throughSmoke,
                              source.depthViews[face], smoke.reach) &&
            isDrawn;
    }
    if (!isDrawn)
      continue;
    place(tile, across, placement.smoke);
    placement.smoke.reach = smoke.reach;
  }
  if (isOpen) {
    commandBuffer.endRenderPass();
    firstBlit = false;
  }

  for (const size_t i : dusty) {
    const PhLightMapSource &source = sources[i];
    uint32_t tile = 0;
    if (!cookiesReady || !out[i].hasDepth || !_impl->cookies.allocateTile(tile))
      continue;
    // Two for each view: how much they hide is in the first half of the tile,
    // and from where to where in the other.
    const int across = source.depthViews.size() > 1 ? 4 : 2;
    const size_t other = static_cast<size_t>(across * across / 2);
    bool isDrawn = source.depthViews.size() <= other;
    for (size_t face = 0; face < source.depthViews.size() && isDrawn; ++face) {
      const PhGpuScissor part = partOf(tile, across, face);
      const auto all = [&](PhGpuCommandBuffer &commands, PhGpuTexture *ends) {
        for (const PhParticleCaster &caster : particles)
          if (isOver(source, caster))
            caster.draw(commands, source.depthViews[face],
                        source.throughSmoke->position, part.w, ends);
      };
      isDrawn =
          _impl->particles.gather(commandBuffer, part.w, all) &&
          _impl->particles.put(commandBuffer, *_impl->cookies.texture(), part,
                               partOf(tile, across, face + other), firstBlit);
      firstBlit = firstBlit && !isDrawn;
    }
    if (isDrawn)
      place(tile, across, out[i].particles);
  }

  if (std::ranges::none_of(
          _impl->rooms, [](const Impl::Room &room) { return room.maps > 0; })) {
    _impl->tiles.clear();
    _impl->valid = false;
    return;
  }
  _impl->refresh(commandBuffer, requests, geometry);
}

bool PhLightMapBaker::bakeCascades(PhGpuCommandBuffer &commandBuffer,
                                   size_t source,
                                   std::span<const PhMatrix4f> views,
                                   PhDepthDrawSink &geometry) {
  if (source >= _impl->rooms.size())
    return false;
  const Impl::Room &room = _impl->rooms[source];
  if (views.size() > static_cast<size_t>(room.maps))
    return false;
  std::vector<Impl::Request> requests;
  for (size_t k = 0; k < views.size(); ++k)
    requests.push_back(
        {views[k], _impl->squareOf(room, static_cast<int>(k)), room.layers});
  return _impl->refresh(commandBuffer, requests, geometry);
}

bool PhLightMapBaker::Impl::refresh(PhGpuCommandBuffer &commands,
                                    std::span<const Request> requests,
                                    PhDepthDrawSink &geometry) {
  if (requests.empty())
    return true;
  // A map is a function of what is in front of the viewpoint and of the
  // viewpoint's own matrix, and of nothing else: not the viewing camera, not
  // time.
  if (tilesOf != depth.size()) {
    // Another texture, with nothing in it.
    tiles.clear();
    tilesOf = depth.size();
    valid = false;
  }
  std::vector<Job> drawn, kept;
  std::vector<PhDepthCaster> now;
  for (const Request &request : requests) {
    now.clear();
    geometry.collectCasters(request.viewProjection, request.layers, now);
    const auto held = tiles.find(request.square);
    if (held == tiles.end() || held->second.layers != request.layers ||
        !sameBits(held->second.viewProjection, request.viewProjection)) {
      std::erase_if(tiles, [&](const auto &each) {
        return each.first.overlaps(request.square);
      });
      Tile &tile = tiles[request.square];
      tile.viewProjection = request.viewProjection;
      tile.layers = request.layers;
      tile.casters = now;
      drawn.push_back({request.square, false, now});
      continue;
    }
    Tile &tile = held->second;
    const bool changed = noteChanges(tile, now);
    tile.casters = now;
    if (!changed)
      continue;

    // What the map kept of it does not have. That one is good for as long as
    // all that is in it is as it was, and little that stands still is not.
    std::vector<PhDepthCaster> moving;
    size_t found = 0;
    size_t still = 0;
    for (const PhDepthCaster &each : now) {
      const auto has = tile.kept.find(each.id);
      if (has != tile.kept.end() && has->second == each.signature) {
        ++found;
        continue;
      }
      moving.push_back(each);
      if (tile.settled(each.id))
        still += weightOf(each);
    }
    if (tile.kept.empty() || found != tile.kept.size() ||
        still > kWorthKeeping) {
      std::vector<PhDepthCaster> standing;
      moving.clear();
      still = 0;
      for (const PhDepthCaster &each : now)
        if (tile.settled(each.id)) {
          standing.push_back(each);
          still += weightOf(each);
        } else {
          moving.push_back(each);
        }
      tile.kept.clear();
      if (still <= kWorthKeeping || !depth.keptTexture() ||
          !ensure(tilePipelines())) {
        drawn.push_back({request.square, false, now});
        continue;
      }
      for (const PhDepthCaster &each : standing)
        tile.kept.emplace(each.id, each.signature);
      kept.push_back({request.square, false, std::move(standing)});
    }
    drawn.push_back({request.square, true, std::move(moving)});
  }

  const bool isDrawn = (kept.empty() || draw(commands, *depth.keptTexture(),
                                             kept, false, geometry)) &&
                       (drawn.empty() || draw(commands, *depth.depthTexture(),
                                              drawn, !valid, geometry));
  if (!isDrawn)
    tiles.clear();
  valid = isDrawn;
  return isDrawn;
}
