#include "render/PhLightMapBaker.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"

#include <cmath>
#include <span>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// The baker's contract, stated without a scene: given a flat list of what each
// source wants baked, where does it go and when is the work skipped.
//
// The cache is checked by counting draws rather than by reading pixels. What is
// under test is whether the pass ran at all, and a pixel can only say what the
// last pass left behind -- a re-render of unchanged geometry produces the same
// image as the skip it was supposed to be.
namespace {

class PhLightMapBakerTest : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhLightMapBakerTest::_engineReady = false;

// Draws nothing and counts how often it was asked to. `casters` stand in for
// the scene's geometry, so a test can say "nothing moved" or "something did"
// without building one: all of them are in every map.
class CountingGeometry : public PhDepthDrawSink {
public:
  void collectCasters(const PhMatrix4f &, uint32_t,
                      std::vector<PhDepthCaster> &out) override {
    out = casters;
  }
  void drawDepth(PhGpuCommandBuffer &, const PhMatrix4f &, int,
                 std::span<const PhDepthCaster> drawn) override {
    ++draws;
    ids.emplace_back();
    for (const PhDepthCaster &each : drawn)
      ids.back().push_back(each.id);
  }
  // What each draw since was of.
  std::vector<std::vector<uint64_t>> taken() { return std::exchange(ids, {}); }

  int draws = 0;
  std::vector<PhDepthCaster> casters = {{1, 1}};
  std::vector<std::vector<uint64_t>> ids;
};
PhMatrix4f viewAt(float x) {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(0, 3) = x;
  return m;
}

// Runs one bake on a real command buffer and submits it.
bool bakeOnce(PhLightMapBaker &baker,
              const std::vector<PhLightMapSource> &sources,
              PhDepthDrawSink &geometry,
              std::vector<PhLightMapPlacement> &out) {
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gpu || !gpu->device())
    return false;
  auto cb = gpu->device()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return false;
  baker.bake(*cb, sources, geometry, out);
  cb->submit();
  return true;
}

// Two tiles overlap when their uv rectangles do. Comparing origins alone would
// pass for tiles of different sizes sharing a corner.
bool tilesOverlap(const PhVector3f &a, const PhVector3f &b) {
  return a.x() < b.x() + b.z() && b.x() < a.x() + a.z() &&
         a.y() < b.y() + b.z() && b.y() < a.y() + a.z();
}

} // namespace

// Each source's map has to land somewhere of its own: a filter tap that strays
// into the neighbouring tile reads another viewpoint's depth and shadows the
// surface with entirely unrelated geometry.
TEST_F(PhLightMapBakerTest, SourcesDoNotShareATile) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  std::vector<PhLightMapSource> sources(3);
  for (int i = 0; i < 3; ++i)
    sources[i].depthViews.push_back(viewAt(static_cast<float>(i)));

  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";

  ASSERT_EQ(placements.size(), 3u);
  for (const auto &placement : placements) {
    ASSERT_TRUE(placement.hasDepth);
    EXPECT_GT(placement.depthTile.z(), 0.0f);
  }
  EXPECT_FALSE(tilesOverlap(placements[0].depthTile, placements[1].depthTile));
  EXPECT_FALSE(tilesOverlap(placements[1].depthTile, placements[2].depthTile));
  EXPECT_FALSE(tilesOverlap(placements[0].depthTile, placements[2].depthTile));
}

// A source that looks in every direction asks for six maps, and the shading
// finds face k beside and below the rectangle it was handed, three to a row. No
// other source's may be among them.
TEST_F(PhLightMapBakerTest, AllDirectionViewsLieTogether) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  std::vector<PhLightMapSource> sources(2);
  for (int face = 0; face < 6; ++face)
    sources[0].depthViews.push_back(viewAt(static_cast<float>(face)));
  sources[1].depthViews.push_back(viewAt(10.0f));

  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";

  ASSERT_TRUE(placements[0].hasDepth);
  ASSERT_TRUE(placements[1].hasDepth);
  EXPECT_EQ(geometry.draws, 7) << "not every view was rasterized";

  const PhVector3f &first = placements[0].depthTile;
  ASSERT_GT(first.z(), 0.0f);
  const int across = PhLightMapBaker::mapsAcross(6);
  for (int face = 0; face < 6; ++face) {
    const PhVector3f tile(
        first.x() + static_cast<float>(face % across) * first.z(),
        first.y() + static_cast<float>(face / across) * first.z(), first.z());
    EXPECT_LE(tile.x() + tile.z(), 1.0f + 1e-6f);
    EXPECT_LE(tile.y() + tile.z(), 1.0f + 1e-6f);
    EXPECT_FALSE(tilesOverlap(tile, placements[1].depthTile)) << face;
  }
}

// Each is as fine as it asks to be, and what does not fit gets less of it
// rather than nothing.
TEST_F(PhLightMapBakerTest, MapsAreAsFineAsThereIsRoomFor) {
  PhLightMapBaker baker;
  CountingGeometry geometry;
  std::vector<PhLightMapSource> sources(3);
  for (int i = 0; i < 3; ++i)
    sources[i].depthViews.push_back(viewAt(static_cast<float>(i)));
  sources[1].depthSize = 4096;
  sources[2].depthSize = 512;
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  EXPECT_EQ(placements[0].depthSize, 1024);
  EXPECT_EQ(placements[1].depthSize, 4096);
  EXPECT_EQ(placements[2].depthSize, 512);
  EXPECT_FLOAT_EQ(placements[1].depthTile.z(),
                  4.0f * placements[0].depthTile.z());
  EXPECT_FALSE(tilesOverlap(placements[0].depthTile, placements[1].depthTile));
  EXPECT_FALSE(tilesOverlap(placements[1].depthTile, placements[2].depthTile));
  EXPECT_FALSE(tilesOverlap(placements[0].depthTile, placements[2].depthTile));

  // Six of 4096 each are more than there may be.
  for (int face = 1; face < 6; ++face)
    sources[1].depthViews.push_back(viewAt(static_cast<float>(10 + face)));
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_EQ(placements[0].depthSize, 1024);
  EXPECT_EQ(placements[1].depthSize, 2048);
  EXPECT_TRUE(placements[2].hasDepth);
}

// Where there is no room at all, the first ones have theirs.
TEST_F(PhLightMapBakerTest, TheLastGoWithoutWhereThereIsNoRoom) {
  PhLightMapBaker baker;
  CountingGeometry geometry;
  std::vector<PhLightMapSource> sources(38);
  for (size_t i = 0; i < sources.size(); ++i)
    sources[i].depthViews.push_back(viewAt(static_cast<float>(i)));
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  for (size_t i = 0; i < sources.size(); ++i)
    EXPECT_EQ(placements[i].hasDepth, i < 36) << i;
}

// The maps that are other ones for each view have their room, and are drawn
// when that view is, if they are not what is there.
TEST_F(PhLightMapBakerTest, CascadesAreDrawnForEachView) {
  PhLightMapBaker baker;
  CountingGeometry geometry;
  std::vector<PhLightMapSource> sources(2);
  sources[0].depthViews.push_back(viewAt(0.0f));
  sources[0].cascades = 3;
  sources[1].depthViews.push_back(viewAt(1.0f));
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  EXPECT_TRUE(placements[0].hasDepth);
  EXPECT_EQ(geometry.draws, 1);
  const auto draw = [&](float x) {
    const int before = geometry.draws;
    auto cb = PhEngine::instance()
                  .findSubsystem<PhGpuServer>()
                  ->device()
                  ->acquireCommandBuffer();
    const PhMatrix4f views[] = {viewAt(x), viewAt(x + 1.0f), viewAt(7.0f)};
    EXPECT_TRUE(baker.bakeCascades(*cb, 0, views, geometry));
    cb->submit();
    return geometry.draws - before;
  };
  EXPECT_EQ(draw(2.0f), 3);
  EXPECT_EQ(draw(2.0f), 0);
  EXPECT_EQ(draw(3.0f), 2);
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_EQ(draw(3.0f), 0);
}

// The maps depend on the geometry and on the viewpoints, not on the camera
// looking at them. The several views of one frame -- a viewport, a render
// texture, each face of a panorama -- would otherwise rebuild the whole atlas
// apiece.
TEST_F(PhLightMapBakerTest, NothingIsRedrawnWhenNothingChanged) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  std::vector<PhLightMapSource> sources(1);
  sources[0].depthViews.push_back(viewAt(0.0f));

  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  const int first = geometry.draws;
  ASSERT_GT(first, 0) << "the first bake drew nothing to reuse";

  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_EQ(geometry.draws, first) << "an unchanged frame rebuilt the atlas";

  // The placement still has to be this call's: only the rasterization is
  // cached, so a view reads the tiles it was just told about either way.
  ASSERT_EQ(placements.size(), 1u);
  EXPECT_TRUE(placements[0].hasDepth);
}

TEST_F(PhLightMapBakerTest, MovedGeometryIsRedrawn) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  std::vector<PhLightMapSource> sources(1);
  sources[0].depthViews.push_back(viewAt(0.0f));

  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  const int first = geometry.draws;

  geometry.casters[0].signature = 2;
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_GT(geometry.draws, first)
      << "the atlas kept a map of geometry that moved";
}

TEST_F(PhLightMapBakerTest, AMovedViewpointIsRedrawn) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  std::vector<PhLightMapSource> sources(1);
  sources[0].depthViews.push_back(viewAt(0.0f));

  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  const int first = geometry.draws;

  // The geometry is untouched; only the light moved. Hashing the scene alone
  // would call this unchanged and leave the shadow where the light used to be.
  sources[0].depthViews[0] = viewAt(5.0f);
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_GT(geometry.draws, first)
      << "the atlas kept a map from where the light no longer is";
}

// Only what is in a map can make it stale.
TEST_F(PhLightMapBakerTest, OnlyTheMapThatChangedIsRedrawn) {
  // Each view has one thing of its own.
  class OneEach : public CountingGeometry {
  public:
    void collectCasters(const PhMatrix4f &view, uint32_t,
                        std::vector<PhDepthCaster> &out) override {
      out = {casters[static_cast<size_t>(view(0, 3))]};
    }
  } geometry;
  geometry.casters = {{1, 1}, {2, 1}, {3, 1}};
  PhLightMapBaker baker;
  std::vector<PhLightMapSource> sources(3);
  for (int i = 0; i < 3; ++i)
    sources[i].depthViews.push_back(viewAt(static_cast<float>(i)));
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  EXPECT_EQ(geometry.taken().size(), 3u);

  geometry.casters[1].signature = 2;
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_EQ(geometry.taken(), (std::vector<std::vector<uint64_t>>{{2}}));

  // With no light at all no map is kept for when there is one again.
  ASSERT_TRUE(bakeOnce(baker, {}, geometry, placements));
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  EXPECT_EQ(geometry.taken().size(), 3u);
}

// Of a map with much in it, what stands still is drawn once more when something
// starts to move, and then only what moves.
TEST_F(PhLightMapBakerTest, WhatStandsStillIsNotDrawnAgain) {
  using Ids = std::vector<std::vector<uint64_t>>;
  PhLightMapBaker baker;
  CountingGeometry geometry;
  geometry.casters = {{1, 1, 5'000'000}, {2, 1, 10}, {3, 1, 10}};
  std::vector<PhLightMapSource> sources(1);
  sources[0].depthViews.push_back(viewAt(0.0f));
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  EXPECT_EQ(geometry.taken(), (Ids{{1, 2, 3}}));
  const auto bake = [&] {
    EXPECT_TRUE(bakeOnce(baker, sources, geometry, placements));
    return geometry.taken();
  };

  geometry.casters[1].signature = 2;
  EXPECT_EQ(bake(), (Ids{{1, 3}, {2}}));
  geometry.casters[1].signature = 3;
  EXPECT_EQ(bake(), (Ids{{2}}));
  EXPECT_EQ(bake(), Ids());
  // Another one: it has to come out of what is kept.
  geometry.casters[2].signature = 2;
  EXPECT_EQ(bake(), (Ids{{1}, {2, 3}}));
  // One that comes, and goes again.
  geometry.casters.push_back({4, 1, 10});
  EXPECT_EQ(bake(), (Ids{{2, 3, 4}}));
  geometry.casters.pop_back();
  EXPECT_EQ(bake(), (Ids{{2, 3}}));
  // What was kept goes: nothing much is left to keep.
  geometry.casters.erase(geometry.casters.begin());
  EXPECT_EQ(bake(), (Ids{{2, 3}}));
  geometry.casters[0].signature = 9;
  EXPECT_EQ(bake(), (Ids{{2, 3}}));
}

// What moved once does not count as moving for good.
TEST_F(PhLightMapBakerTest, WhatSettledIsKeptAgain) {
  PhLightMapBaker baker;
  CountingGeometry geometry;
  geometry.casters = {{1, 1, 5'000'000}, {2, 1, 5'000'000}, {3, 1, 10}};
  std::vector<PhLightMapSource> sources(1);
  sources[0].depthViews.push_back(viewAt(0.0f));
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  geometry.casters[1].signature = 2;
  ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
  geometry.taken();
  bool isAlone = false;
  for (uint64_t step = 0; step < 200 && !isAlone; ++step) {
    geometry.casters[2].signature = 10 + step;
    ASSERT_TRUE(bakeOnce(baker, sources, geometry, placements));
    const auto drawn = geometry.taken();
    isAlone = drawn.back() == std::vector<uint64_t>{3};
  }
  EXPECT_TRUE(isAlone) << "the big one that moved once is still drawn";
}
// A source is given a cookie tile exactly when it declares an image. Anything
// else and a source that samples its image itself -- a projector shading as a
// decal does -- would take a tile away from a light that has nowhere else to
// read one from.
TEST_F(PhLightMapBakerTest, OnlySourcesWithAnImageTakeACookieTile) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gpu, nullptr);
  ASSERT_NE(gpu->device(), nullptr);
  auto texture = gpu->device()->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setSize(16, 16);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  ASSERT_TRUE(texture->create());

  std::vector<PhLightMapSource> sources(2);
  sources[0].depthViews.push_back(viewAt(0.0f));
  sources[1].depthViews.push_back(viewAt(1.0f));
  sources[1].cookie = texture.get();

  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";

  EXPECT_FALSE(placements[0].hasCookie)
      << "a source projecting no image was still given a tile of the atlas";
  EXPECT_TRUE(placements[1].hasCookie)
      << "the source's image has nowhere to be read from";
}

// A hundred stains of one picture take one tile, and what else they show has
// its own.
TEST_F(PhLightMapBakerTest, OneImageHasOneTile) {
  PhLightMapBaker baker;
  CountingGeometry geometry;
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gpu, nullptr);
  ASSERT_NE(gpu->device(), nullptr);
  std::unique_ptr<PhGpuTexture> textures[2];
  for (auto &texture : textures) {
    texture = gpu->device()->newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(16, 16);
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    ASSERT_TRUE(texture->create());
  }
  std::vector<PhLightMapSource> sources(100);
  for (auto &source : sources) {
    source.isDecal = true;
    source.cookie = textures[0].get();
  }
  sources[7].cookie = nullptr;
  sources[7].details = {textures[1].get(), textures[0].get()};
  std::vector<PhLightMapPlacement> placements;
  if (!bakeOnce(baker, sources, geometry, placements))
    GTEST_SKIP() << "no GPU device";
  for (size_t i = 0; i < sources.size(); ++i) {
    EXPECT_EQ(placements[i].hasCookie, i != 7);
    if (i != 7)
      EXPECT_EQ(placements[i].cookieTile, placements[0].cookieTile);
  }
  EXPECT_FALSE(
      tilesOverlap(placements[7].detailTiles[0], placements[0].cookieTile));
  EXPECT_EQ(placements[7].detailTiles[1], placements[0].cookieTile);
  EXPECT_EQ(placements[0].detailTiles[0].z(), 0.0f);
}

// Nothing casts a shadow, on the first frame there is.
TEST_F(PhLightMapBakerTest, AnImageNeedsNoShadow) {
  PhLightMapBaker baker;
  CountingGeometry geometry;

  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gpu, nullptr);
  ASSERT_NE(gpu->device(), nullptr);
  auto texture = gpu->device()->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setSize(16, 16);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  ASSERT_TRUE(texture->create());

  for (const bool isSurface : {false, true}) {
    std::vector<PhLightMapSource> sources(1);
    sources[0].cookie = texture.get();
    sources[0].isSurface = isSurface;
    std::vector<PhLightMapPlacement> placements;
    if (!bakeOnce(baker, sources, geometry, placements))
      GTEST_SKIP() << "no GPU device";
    EXPECT_TRUE(placements[0].hasCookie);
    EXPECT_FALSE(placements[0].hasDepth);
    EXPECT_EQ(placements[0].cookieLinear, isSurface);
  }
  EXPECT_EQ(geometry.draws, 0);
}
