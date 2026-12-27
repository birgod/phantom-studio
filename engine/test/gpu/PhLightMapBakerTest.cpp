#include "render/PhLightMapBaker.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"

#include <cmath>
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

// Draws nothing and counts how often it was asked to. `signature` stands in for
// the scene's geometry, so a test can say "nothing moved" or "something did"
// without building one.
class CountingGeometry : public PhDepthDrawSink {
public:
  void drawDepth(PhGpuCommandBuffer &, const PhMatrix4f &, uint32_t,
                 int) override {
    ++draws;
  }
  uint64_t geometrySignature(uint32_t) const override { return signature; }

  int draws = 0;
  uint64_t signature = 1;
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
// finds face k by advancing k tiles from the rectangle it was handed. That only
// works if the six went out back to back, so the baker must not interleave
// another source's tile among them.
TEST_F(PhLightMapBakerTest, AllDirectionViewsGetConsecutiveTiles) {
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

  // Reconstruct the index the shading would compute, the same way the shader
  // does: the tile grid is square and addressed row by row.
  const float extent = placements[0].depthTile.z();
  ASSERT_GT(extent, 0.0f);
  const uint32_t side = baker.depthTilesPerSide();
  auto indexOf = [&](const PhVector3f &tile) {
    return static_cast<uint32_t>(std::lround(tile.y() / extent)) * side +
           static_cast<uint32_t>(std::lround(tile.x() / extent));
  };
  EXPECT_EQ(indexOf(placements[1].depthTile),
            indexOf(placements[0].depthTile) + 6)
      << "the second source landed inside the first source's six faces";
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

  geometry.signature = 2;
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
