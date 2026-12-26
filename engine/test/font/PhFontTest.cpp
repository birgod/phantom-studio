#include <core/PhImage.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhTextLayout.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include <gtest/gtest.h>

namespace {

// Find any usable TrueType font on the host. The PhFontFace foundation has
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
    ASSERT_TRUE(_font.open(_path));
  }
  std::string _path;
  PhFontFace _font;
};

TEST_F(PhFontTest, LoadsFaceAndMetrics) {
  const PhFontMetrics &m = _font.metrics();
  EXPECT_GT(m.unitsPerEm, 0);
  EXPECT_GT(m.ascent, 0.0f);
  EXPECT_LT(m.descent, 0.0f);
  EXPECT_GT(m.lineHeight, 0.0f);
}

TEST_F(PhFontTest, GlyphMetricsAndCoverage) {
  EXPECT_TRUE(_font.hasGlyph(U'A'));
  PhGlyphMetrics gm = _font.glyphMetrics(U'A');
  EXPECT_GT(gm.advance, 0.0f);
  EXPECT_GT(gm.width, 0.0f);
  EXPECT_GT(gm.height, 0.0f);
  EXPECT_TRUE(gm.hasOutline);

  // Space has advance but no outline.
  PhGlyphMetrics sp = _font.glyphMetrics(U' ');
  EXPECT_GT(sp.advance, 0.0f);
  EXPECT_FALSE(sp.hasOutline);
}

TEST_F(PhFontTest, OutlineAndMesh) {
  const PhGlyphContours &contours = _font.glyphContours(U'A');
  ASSERT_FALSE(contours.empty());
  for (const auto &ring : contours)
    EXPECT_GE(ring.size(), 3u);

  // 'A' encloses one hole -> at least two contours.
  EXPECT_GE(contours.size(), 2u);

  const PhGlyphMesh &mesh = _font.glyphMesh(U'A');
  EXPECT_FALSE(mesh.vertices.empty());
  EXPECT_FALSE(mesh.indices.empty());
  EXPECT_EQ(mesh.indices.size() % 3, 0u);
  for (uint32_t i : mesh.indices)
    EXPECT_LT(i, mesh.vertices.size());
}

TEST_F(PhFontTest, CurvesAreRoundInLargeLetters) {
  for (const char32_t letter : {U'O', U'o', U'C'}) {
    float off = 0.0f;
    size_t points = 0;
    for (const auto &ring : _font.glyphContours(letter)) {
      points += ring.size();
      for (size_t i = 0; i < ring.size(); ++i) {
        const PhVector2f a = ring[i];
        const PhVector2f b = ring[(i + 1) % ring.size()];
        const PhVector2f c = ring[(i + 2) % ring.size()];
        const float ux = b.x() - a.x(), uy = b.y() - a.y();
        const float vx = c.x() - b.x(), vy = c.y() - b.y();
        const float turn =
            std::abs(std::atan2(ux * vy - uy * vx, ux * vx + uy * vy));
        // How far an arc that turns as much is from its chord; a corner is
        // none.
        if (turn < 0.5f)
          off = std::max(off, std::max(std::hypot(ux, uy), std::hypot(vx, vy)) *
                                  turn / 8.0f);
      }
    }
    EXPECT_LT(off, 1.5e-4f) << "of the em";
    EXPECT_LT(points, 1000u);
  }
}

TEST_F(PhFontTest, ContourCacheIsStable) {
  const PhGlyphContours &a = _font.glyphContours(U'B');
  const PhGlyphContours &b = _font.glyphContours(U'B');
  EXPECT_EQ(&a, &b); // cached: same reference
}

TEST_F(PhFontTest, RasterBitmap) {
  PhGlyphBitmap bmp = _font.glyphBitmap(U'A', 64);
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
  PhTextLayout l = phLayoutText(_font, "AB");
  ASSERT_EQ(l.glyphs.size(), 2u);
  EXPECT_FLOAT_EQ(l.glyphs[0].x, 0.0f);
  EXPECT_GT(l.glyphs[1].x, l.glyphs[0].x); // pen advanced
  EXPECT_EQ(l.lineCount, 1);
  EXPECT_GT(l.width, 0.0f);
  EXPECT_GT(l.height, 0.0f);
}

TEST_F(PhFontTest, LayoutMultilineAndAlign) {
  PhTextLayout l = phLayoutText(_font, "A\nBB");
  EXPECT_EQ(l.lineCount, 2);
  // Second line baseline is below the first (more negative y).
  float line0Y = l.glyphs.front().y;
  float line1Y = l.glyphs.back().y;
  EXPECT_LT(line1Y, line0Y);

  // Right alignment shifts the shorter line rightward.
  PhTextLayout left = phLayoutText(_font, "A\nBB", PhTextAlign::Left);
  PhTextLayout right = phLayoutText(_font, "A\nBB", PhTextAlign::Right);
  EXPECT_GT(right.glyphs.front().x, left.glyphs.front().x);
}

TEST_F(PhFontTest, LettersAreSetApart) {
  const PhTextLayout close = phLayoutText(_font, "ABC\nA"),
                     apart = phLayoutText(_font, "ABC\nA", PhTextAlign::Right,
                                          1.0f, 0.5f);
  // Between them, and not after the last.
  EXPECT_NEAR(apart.width, close.width + 1.0f, 1e-5f);
  EXPECT_NEAR(apart.glyphs[2].x, close.glyphs[2].x + 1.0f, 1e-5f);
  EXPECT_NEAR(apart.glyphs[3].x + apart.glyphs[3].advance, apart.width, 1e-5f);
}

// What a text looks like is up to the font, so of these there are only those
// that DejaVu Sans has.
class PhTextShapingTest : public PhFontTest {
protected:
  void SetUp() override {
    PhFontTest::SetUp();
    if (!IsSkipped() && _path.find("DejaVuSans.ttf") == std::string::npos)
      GTEST_SKIP() << "no DejaVu Sans on host";
  }
  // Which characters are drawn, from left to right.
  static std::vector<uint32_t> clustersOf(const PhTextLayout &layout) {
    std::vector<uint32_t> clusters;
    for (const PhPositionedGlyph &glyph : layout.glyphs)
      clusters.push_back(glyph.cluster);
    return clusters;
  }
  using Clusters = std::vector<uint32_t>;
};

TEST_F(PhTextShapingTest, LettersThatGoTogetherAreOneUnlessSetApart) {
  const PhTextLayout one = phLayoutText(_font, "afib");
  EXPECT_EQ(clustersOf(one), (Clusters{0, 1, 3}));
  EXPECT_NE(one.glyphs[1].glyph, _font.glyphOf(U'f'));
  EXPECT_EQ(one.glyphs[0].glyph, _font.glyphOf(U'a'));
  const PhTextLayout apart =
      phLayoutText(_font, "afib", PhTextAlign::Left, 1.0f, 0.1f);
  EXPECT_EQ(clustersOf(apart), (Clusters{0, 1, 2, 3}));
}

TEST_F(PhTextShapingTest, ArabicJoinsAndGoesFromRightToLeft) {
  // beh, yeh, teh
  const std::u32string letters = U"\u0628\u064A\u062A";
  const PhTextLayout word = phLayoutText(_font, "\u0628\u064A\u062A");
  ASSERT_EQ(clustersOf(word), (Clusters{2, 1, 0}));
  for (const PhPositionedGlyph &glyph : word.glyphs) {
    EXPECT_TRUE(glyph.isRightToLeft);
    EXPECT_EQ(glyph.codepoint, letters[glyph.cluster]);
    EXPECT_NE(glyph.glyph, PhGlyph{});
    // Each is another than it is by itself.
    EXPECT_NE(glyph.glyph, _font.glyphOf(glyph.codepoint));
  }
  EXPECT_LT(word.glyphs[0].x, word.glyphs[2].x);
}

TEST_F(PhTextShapingTest, EachPartGoesTheWayItIsRead) {
  // Hebrew within English, and a number within that, which is read as ever.
  EXPECT_EQ(clustersOf(phLayoutText(_font, "a \u05D0\u05D1 12 b")),
            (Clusters{0, 1, 5, 6, 4, 3, 2, 7, 8}));
  // One that begins with Hebrew has what comes after it on the left.
  EXPECT_EQ(clustersOf(phLayoutText(_font, "\u05D0 a")), (Clusters{2, 1, 0}));
  // Each line by itself; the numbers go on over its end.
  const PhTextLayout two = phLayoutText(_font, "\u05D0\u05D1\nab");
  EXPECT_EQ(clustersOf(two), (Clusters{1, 0, 3, 4}));
  EXPECT_EQ(two.glyphs[2].line, 1);
  EXPECT_FLOAT_EQ(two.glyphs[2].baseline, two.lastBaseline);
  EXPECT_LT(two.lastBaseline, 0.0f);
}

TEST_F(PhTextShapingTest, AMarkStaysOnItsLetter) {
  // There is no such letter with that mark, so it is put on it.
  const std::string text = "x\u0323y";
  const PhTextLayout close = phLayoutText(_font, text),
                     apart = phLayoutText(_font, text, PhTextAlign::Left, 1.0f,
                                          0.5f);
  ASSERT_EQ(clustersOf(close), (Clusters{0, 0, 2}));
  EXPECT_NEAR(apart.glyphs[1].x - apart.glyphs[0].x,
              close.glyphs[1].x - close.glyphs[0].x, 1e-6f);
  EXPECT_NEAR(apart.width, close.width + 0.5f, 1e-5f);
  // Where it is put is not where the line is.
  EXPECT_FLOAT_EQ(close.glyphs[1].baseline, 0.0f);
  EXPECT_FLOAT_EQ(close.lastBaseline, 0.0f);
}

TEST_F(PhTextShapingTest, NothingAndEmptyLinesHavePlacesToo) {
  const PhTextLayout none = phLayoutText(_font, "");
  EXPECT_EQ(none.lineCount, 1);
  EXPECT_TRUE(none.glyphs.empty());
  EXPECT_EQ(phLayoutText(_font, "a\n\nb\n").lineCount, 4);
  EXPECT_FALSE(_font.hasGlyph(U'\U000F0000'));
  ASSERT_EQ(phLayoutText(_font, "\U000F0000").glyphs.size(), 1u);
}

} // namespace
