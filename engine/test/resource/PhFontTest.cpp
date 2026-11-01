#include <PhFileFontResource.hpp>
#include <PhImage.hpp>
#include <PhTextLayout.hpp>
#include <filesystem>
#include <gtest/gtest.h>

namespace {

// Find any usable TrueType font on the host. The PhFontResource foundation has
// no GPU dependency, so the test only needs a valid .ttf to exercise face
// loading, metrics, outlines, meshes and bitmap generation.
std::string findFont() {
  const char *candidates[] = {
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/share/fonts/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
      "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
      "/System/Library/Fonts/Supplemental/Arial.ttf",
      "/Library/Fonts/Arial.ttf",
      "C:/Windows/Fonts/arial.ttf",
  };
  for (const char *c : candidates)
    if (std::filesystem::exists(c))
      return c;
  // Fall back to the first .ttf found under the common font roots.
  for (const char *root : {"/usr/share/fonts", "/Library/Fonts"})
    if (std::filesystem::exists(root))
      for (auto &e : std::filesystem::recursive_directory_iterator(root))
        if (e.is_regular_file() && e.path().extension() == ".ttf")
          return e.path().string();
  return {};
}

class PhFontTest : public ::testing::Test {
protected:
  void SetUp() override {
    _path = findFont();
    if (_path.empty())
      GTEST_SKIP() << "no TrueType font available on host";
    _font.setSourcePath(_path);
    _font.load();
    ASSERT_TRUE(_font.isFaceReady());
  }
  std::string _path;
  PhFileFontResource _font;
};

TEST_F(PhFontTest, LoadsFaceAndMetrics) {
  const PhFontMetrics &m = _font.face().metrics();
  EXPECT_GT(m.unitsPerEm, 0);
  EXPECT_GT(m.ascent, 0.0f);
  EXPECT_LT(m.descent, 0.0f);
  EXPECT_GT(m.lineHeight, 0.0f);
}

TEST_F(PhFontTest, GlyphMetricsAndCoverage) {
  EXPECT_TRUE(_font.face().hasGlyph(U'A'));
  PhGlyphMetrics gm = _font.face().glyphMetrics(U'A');
  EXPECT_GT(gm.advance, 0.0f);
  EXPECT_GT(gm.width, 0.0f);
  EXPECT_GT(gm.height, 0.0f);
  EXPECT_TRUE(gm.hasOutline);

  // Space has advance but no outline.
  PhGlyphMetrics sp = _font.face().glyphMetrics(U' ');
  EXPECT_GT(sp.advance, 0.0f);
  EXPECT_FALSE(sp.hasOutline);
}

TEST_F(PhFontTest, OutlineAndMesh) {
  const PhGlyphContours &contours = _font.face().glyphContours(U'A');
  ASSERT_FALSE(contours.empty());
  for (const auto &ring : contours)
    EXPECT_GE(ring.size(), 3u);

  // 'A' encloses one hole -> at least two contours.
  EXPECT_GE(contours.size(), 2u);

  const PhGlyphMesh &mesh = _font.face().glyphMesh(U'A');
  EXPECT_FALSE(mesh.vertices.empty());
  EXPECT_FALSE(mesh.indices.empty());
  EXPECT_EQ(mesh.indices.size() % 3, 0u);
  for (uint32_t i : mesh.indices)
    EXPECT_LT(i, mesh.vertices.size());
}

TEST_F(PhFontTest, ContourCacheIsStable) {
  const PhGlyphContours &a = _font.face().glyphContours(U'B');
  const PhGlyphContours &b = _font.face().glyphContours(U'B');
  EXPECT_EQ(&a, &b); // cached: same reference
}

TEST_F(PhFontTest, RasterBitmap) {
  PhGlyphBitmap bmp = _font.face().glyphBitmap(U'A', 64);
  ASSERT_TRUE(bmp.image);
  EXPECT_EQ(bmp.image->format(), PhImage::Format::R8);
  EXPECT_GT(bmp.image->width(), 0);
  EXPECT_GT(bmp.image->height(), 0);
}

TEST(PhTextLayoutTest, Utf8Decode) {
  std::vector<char32_t> cps = phDecodeUtf8("A\xE3\x81\x82");
  ASSERT_EQ(cps.size(), 2u);
  EXPECT_EQ(cps[0], U'A');
  EXPECT_EQ(cps[1], U'\u3042');
}

TEST_F(PhFontTest, LayoutAdvancesPen) {
  PhTextLayout l = phLayoutText(_font.face(), "AB");
  ASSERT_EQ(l.glyphs.size(), 2u);
  EXPECT_FLOAT_EQ(l.glyphs[0].x, 0.0f);
  EXPECT_GT(l.glyphs[1].x, l.glyphs[0].x); // pen advanced
  EXPECT_EQ(l.lineCount, 1);
  EXPECT_GT(l.width, 0.0f);
  EXPECT_GT(l.height, 0.0f);
}

TEST_F(PhFontTest, LayoutMultilineAndAlign) {
  PhTextLayout l = phLayoutText(_font.face(), "A\nBB");
  EXPECT_EQ(l.lineCount, 2);
  // Second line baseline is below the first (more negative y).
  float line0Y = l.glyphs.front().y;
  float line1Y = l.glyphs.back().y;
  EXPECT_LT(line1Y, line0Y);

  // Right alignment shifts the shorter line rightward.
  PhTextLayout left = phLayoutText(_font.face(), "A\nBB", PhTextAlign::Left);
  PhTextLayout right = phLayoutText(_font.face(), "A\nBB", PhTextAlign::Right);
  EXPECT_GT(right.glyphs.front().x, left.glyphs.front().x);
}

} // namespace
