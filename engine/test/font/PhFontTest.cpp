#include <core/PhCodePoints.hpp>
#include <core/PhImage.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhRuby.hpp>
#include <font/PhTextLayout.hpp>
#include <font/PhTextPhrases.hpp>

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

// ── Lines no longer than they may be ────────────────────────────────────────

PhTextSettings wrapped(float length, PhTextAlign align = PhTextAlign::Left) {
  PhTextSettings settings;
  settings.wrapLength = length;
  settings.align = align;
  return settings;
}
// The characters of each line, one after the other as they are read.
std::vector<std::u32string> linesOf(const PhTextLayout &layout) {
  std::vector<std::pair<uint32_t, const PhPositionedGlyph *>> order;
  for (const PhPositionedGlyph &glyph : layout.glyphs)
    order.emplace_back(glyph.cluster, &glyph);
  std::ranges::stable_sort(order, {},
                           [](const auto &each) { return each.first; });
  std::vector<std::u32string> lines(layout.lineCount);
  for (const auto &[cluster, glyph] : order)
    lines[glyph->line] += glyph->codepoint;
  return lines;
}
using Lines = std::vector<std::u32string>;

TEST_F(PhFontTest, WordsGoOnInTheNextLine) {
  const float hello = phLayoutText(_font, "hello").width;
  const std::string text = "hello hello  hello";
  const PhTextLayout two = phLayoutText(_font, text, wrapped(hello * 2.5f));
  EXPECT_EQ(linesOf(two), (Lines{U"hello hello", U"hello"}));
  // As wide as it may be, and not as it is.
  EXPECT_FLOAT_EQ(two.width, hello * 2.5f);
  EXPECT_NEAR(two.glyphs[11].baseline, -_font.metrics().lineHeight, 1e-5f);
  EXPECT_FLOAT_EQ(two.glyphs[11].x, two.glyphs[0].x);
  // Which it was of the text is as before.
  EXPECT_EQ(two.glyphs[11].cluster, 13u);
  // Just as long is not too long, and the spaces behind it do not count.
  EXPECT_EQ(linesOf(phLayoutText(_font, text, wrapped(hello))),
            (Lines{U"hello", U"hello", U"hello"}));
  EXPECT_EQ(phLayoutText(_font, "hello   ", wrapped(hello)).lineCount, 1);
  // Aligned within that width.
  const PhTextLayout right =
      phLayoutText(_font, "hello", wrapped(hello * 3, PhTextAlign::Right));
  EXPECT_NEAR(right.glyphs[0].x, two.glyphs[0].x + hello * 2, 1e-5f);
  // With none, or one that is never reached, nothing is another.
  EXPECT_EQ(phLayoutText(_font, text, wrapped(0)).width,
            phLayoutText(_font, text).width);
  EXPECT_EQ(linesOf(phLayoutText(_font, text, wrapped(1000))),
            Lines{U"hello hello  hello"});
}

TEST_F(PhFontTest, WhatIsTooLongByItselfIsTakenApart) {
  const float m = phLayoutText(_font, "m").width;
  EXPECT_EQ(linesOf(phLayoutText(_font, "a mmmmm a", wrapped(m * 2.2f))),
            (Lines{U"a", U"mm", U"mm", U"m a"}));
  // A letter there has to be in each.
  EXPECT_EQ(linesOf(phLayoutText(_font, "mmm", wrapped(m * 0.1f))),
            (Lines{U"m", U"m", U"m"}));
  // Its mark is not a letter.
  const PhTextLayout marked = phLayoutText(_font, "m\u0323m", wrapped(m));
  EXPECT_EQ(marked.lineCount, 2);
  // What is asked for by hand stays, and an empty line is one.
  EXPECT_EQ(linesOf(phLayoutText(_font, "a\n\nmmm\n", wrapped(m * 2.2f))),
            (Lines{U"a", U"", U"mm", U"m", U""}));
  EXPECT_EQ(phLayoutText(_font, "   ", wrapped(m * 0.1f)).lineCount, 1);
  EXPECT_EQ(phLayoutText(_font, "", wrapped(m)).lineCount, 1);
  PhTextSettings apart = wrapped(m * 2.2f);
  apart.letterSpacing = m * 0.5f;
  EXPECT_EQ(phLayoutText(_font, "mm", apart).lineCount, 2);
}

// Whatever its font has: a letter it does not is as wide as any other.
TEST_F(PhFontTest, JapaneseMayGoOnWithAWholePhrase) {
  const auto lines = [&](std::u32string_view text, float letters,
                         bool isWhole = true) {
    const std::string utf8 = phFromCodePoints(text);
    const std::vector<uint32_t> phrases = phPhraseStarts(text);
    PhTextSettings settings =
        wrapped(phLayoutText(_font, "\u3042").width * letters);
    if (isWhole)
      settings.phrases = phrases;
    return linesOf(phLayoutText(_font, utf8, settings));
  };
  const std::u32string_view text = U"あなたの毎日を、もっと楽しく。";
  EXPECT_EQ(lines(text, 6.5f, false),
            (Lines{U"あなたの毎日", U"を、もっと楽", U"しく。"}));
  EXPECT_EQ(lines(text, 6.5f),
            (Lines{U"あなたの", U"毎日を、", U"もっと", U"楽しく。"}));
  EXPECT_EQ(lines(text, 7.5f),
            (Lines{U"あなたの", U"毎日を、もっと", U"楽しく。"}));
  // One that is too long by itself is broken as ever, and the next one begins
  // a line where it can.
  EXPECT_EQ(lines(U"ご応募お待ちしております想いを", 5.5f).front(),
            U"ご応募お待");
  EXPECT_EQ(lines(text, 3.5f), (Lines{U"あなた", U"の", U"毎日", U"を、",
                                      U"もっと", U"楽し", U"く。"}));
  // Of each paragraph by itself, wherever that is in the text.
  EXPECT_EQ(lines(U"想いをかたちに\n想いをかたちに", 5.5f),
            (Lines{U"想いを", U"かたちに", U"想いを", U"かたちに"}));
  // Parted by hand.
  EXPECT_EQ(lines(U"想いをかたちに", 2.5f).front(), U"想い");
  EXPECT_EQ(lines(U"想\u200Bいをかたちに", 2.5f).front(), U"想\u200B");
  // Nothing is known of these.
  EXPECT_EQ(lines(U"今天天气很好", 4.5f), (Lines{U"今天天气", U"很好"}));
  const std::u32string_view latin = U"one two-three four";
  for (const float letters : {4.0f, 6.0f, 9.0f})
    EXPECT_EQ(lines(latin, letters), lines(latin, letters, false));
}

TEST_F(PhTextShapingTest, EachLineGoesTheWayItIsReadByItself) {
  // Two words of Hebrew, the first of which is above the other.
  const std::string text = "\u05D0\u05D1 \u05D2\u05D3";
  const float word = phLayoutText(_font, "\u05D0\u05D1").width;
  EXPECT_EQ(clustersOf(phLayoutText(_font, text)), (Clusters{4, 3, 2, 1, 0}));
  EXPECT_EQ(clustersOf(phLayoutText(_font, text, wrapped(word * 1.4f))),
            (Clusters{1, 0, 4, 3}));
}

// ── Chinese and Japanese ────────────────────────────────────────────────────

class PhJapaneseTextTest : public ::testing::Test {
protected:
  void SetUp() override {
    if (!_font.open("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"))
      GTEST_SKIP() << "no Noto Sans CJK on host";
  }
  static PhTextSettings down(float length = 0.0f) {
    PhTextSettings settings;
    settings.isVertical = true;
    settings.wrapLength = length;
    return settings;
  }
  // The middle of what is drawn of a glyph, where it stands.
  PhVector2f middleOf(const PhPositionedGlyph &glyph) const {
    PhVector2f least(1e9f, 1e9f), most(-1e9f, -1e9f);
    for (const auto &contour : _font.glyphContours(glyph.glyph))
      for (const PhVector2f &p : contour) {
        const auto &[a, b, c, d] = glyph.shape;
        const PhVector2f at(glyph.x + a * p.x() + c * p.y(),
                            glyph.y + b * p.x() + d * p.y());
        least = {std::min(least.x(), at.x()), std::min(least.y(), at.y())};
        most = {std::max(most.x(), at.x()), std::max(most.y(), at.y())};
      }
    return PhVector2f((least + most) * 0.5f);
  }
  static bool lies(const PhPositionedGlyph &glyph) {
    return glyph.shape == std::array<float, 4>{0.0f, -1.0f, 1.0f, 0.0f};
  }
  static bool stands(const PhPositionedGlyph &glyph) {
    return glyph.shape[1] == 0.0f && glyph.shape[3] == 1.0f;
  }
  PhFontFace _font;
};

TEST_F(PhJapaneseTextTest, NoLineBeginsOrEndsWithWhatMayNotBeThere) {
  EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋冬春夏", wrapped(4))),
            (Lines{U"春夏秋冬", U"春夏"}));
  // A full stop, a small letter and a long sound take the one before along.
  EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋冬。春", wrapped(4))),
            (Lines{U"春夏秋", U"冬。春"}));
  EXPECT_EQ(linesOf(phLayoutText(_font, "あいうしゃ", wrapped(4))),
            (Lines{U"あいう", U"しゃ"}));
  EXPECT_EQ(linesOf(phLayoutText(_font, "アイウキー", wrapped(4))),
            (Lines{U"アイウ", U"キー"}));
  // A bracket goes with what is in it.
  EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋「冬」", wrapped(4))),
            (Lines{U"春夏秋", U"「冬」"}));
  // Words of Latin letters within are not taken apart, nor numbers.
  EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋stage冬", wrapped(4))),
            (Lines{U"春夏秋", U"stage冬"}));
  // One that is set in stays so.
  EXPECT_EQ(linesOf(phLayoutText(_font, "　春夏秋冬", wrapped(4))),
            (Lines{U"　春夏秋", U"冬"}));
}

TEST_F(PhJapaneseTextTest, LinesGoDownAndFromRightToLeft) {
  const PhTextLayout two = phLayoutText(_font, "春夏\n秋", down());
  ASSERT_EQ(two.glyphs.size(), 3u);
  EXPECT_TRUE(two.isVertical);
  const PhFontMetrics &m = _font.metrics();
  EXPECT_FLOAT_EQ(two.height, 2.0f);
  EXPECT_NEAR(two.width, m.ascent - m.descent + m.lineHeight, 1e-5f);
  EXPECT_FLOAT_EQ(two.top, 0.0f);
  // Each in the middle of a square of its own, one below the other.
  const PhVector2f spring = middleOf(two.glyphs[0]),
                   summer = middleOf(two.glyphs[1]),
                   autumn = middleOf(two.glyphs[2]);
  EXPECT_NEAR(spring.y(), -0.5f, 0.05f);
  EXPECT_NEAR(summer.y(), -1.5f, 0.05f);
  EXPECT_NEAR(autumn.y(), -0.5f, 0.05f);
  EXPECT_NEAR(spring.x(), two.glyphs[0].baseline, 0.05f);
  EXPECT_NEAR(spring.x() - autumn.x(), m.lineHeight, 0.05f);
  EXPECT_FLOAT_EQ(two.glyphs[1].along, 1.0f);
  EXPECT_EQ(two.glyphs[2].line, 1);
  EXPECT_NEAR(two.lastBaseline, two.glyphs[2].baseline, 1e-5f);

  // Right is the bottom.
  PhTextSettings settings = down();
  settings.align = PhTextAlign::Right;
  const PhTextLayout ends = phLayoutText(_font, "春夏\n秋", settings);
  EXPECT_NEAR(middleOf(ends.glyphs[2]).y(), -1.5f, 0.05f);
  EXPECT_FLOAT_EQ(ends.glyphs[2].along, 1.0f);

  EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋冬。春", down(4))),
            (Lines{U"春夏秋", U"冬。春"}));
}

TEST_F(PhJapaneseTextTest, SomeAreOthersInLinesThatGoDown) {
  const PhTextLayout across = phLayoutText(_font, "「ー。っ"),
                     along = phLayoutText(_font, "「ー。っ", down());
  ASSERT_EQ(along.glyphs.size(), 4u);
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_NE(along.glyphs[i].glyph, across.glyphs[i].glyph) << i;
    EXPECT_TRUE(stands(along.glyphs[i])) << i;
  }
  // A full stop is at the upper right of its square.
  const PhVector2f stop = middleOf(along.glyphs[2]);
  EXPECT_GT(stop.x(), along.glyphs[2].baseline + 0.2f);
  EXPECT_GT(stop.y(), -2.5f);
}

TEST_F(PhJapaneseTextTest, LatinLettersLieAndShortNumbersStand) {
  const PhTextLayout text = phLayoutText(_font, "春AB夏", down());
  ASSERT_EQ(text.glyphs.size(), 4u);
  EXPECT_TRUE(stands(text.glyphs[0]));
  EXPECT_TRUE(lies(text.glyphs[1]));
  EXPECT_TRUE(lies(text.glyphs[2]));
  EXPECT_TRUE(stands(text.glyphs[3]));
  // Read from top to bottom, in the middle of the line.
  EXPECT_LT(middleOf(text.glyphs[2]).y(), middleOf(text.glyphs[1]).y());
  EXPECT_NEAR(middleOf(text.glyphs[1]).x(), text.glyphs[1].baseline, 0.02f);
  EXPECT_NEAR(text.height, 2.0f + phLayoutText(_font, "AB").width, 1e-4f);

  const PhTextLayout date = phLayoutText(_font, "2026年12月5日", down());
  ASSERT_EQ(date.glyphs.size(), 10u);
  EXPECT_TRUE(lies(date.glyphs[0])); // too long
  const PhPositionedGlyph &one = date.glyphs[5], &two = date.glyphs[6];
  EXPECT_TRUE(stands(one));
  EXPECT_TRUE(stands(two));
  // Side by side, no wider than a letter, and as one of them.
  EXPECT_EQ(one.cluster, two.cluster);
  EXPECT_LT(middleOf(one).x(), middleOf(two).x());
  EXPECT_NEAR(middleOf(one).y(), middleOf(two).y(), 0.02f);
  EXPECT_NEAR((middleOf(one).x() + middleOf(two).x()) * 0.5f, one.baseline,
              0.05f);
  EXPECT_FLOAT_EQ(one.advance + two.advance, 1.0f);
  EXPECT_LE(one.shape[0], 1.0f);
  EXPECT_TRUE(stands(date.glyphs[8]));
  EXPECT_NEAR(middleOf(date.glyphs[8]).x(), one.baseline, 0.05f);

  PhTextSettings none = down();
  none.uprightDigits = 0;
  EXPECT_TRUE(lies(phLayoutText(_font, "12月", none).glyphs[0]));
  // Of a word, or with a point in it, they lie as the rest does.
  EXPECT_TRUE(lies(phLayoutText(_font, "A4", down()).glyphs[1]));
  EXPECT_TRUE(lies(phLayoutText(_font, "3.5度", down()).glyphs[0]));
  EXPECT_TRUE(stands(phLayoutText(_font, "春 12 夏", down()).glyphs[2]));
}

// ── Lines all as long ───────────────────────────────────────────────────────

TEST_F(PhFontTest, WhatALineMissesGoesBetweenItsWords) {
  const float hello = phLayoutText(_font, "hello").width;
  const float space = phLayoutText(_font, "a b").width -
                      phLayoutText(_font, "a").width -
                      phLayoutText(_font, "b").width;
  PhTextSettings settings = wrapped(hello * 4.0f);
  const std::string text = "hello hello hello hello hello";
  const PhTextLayout ragged = phLayoutText(_font, text, settings);
  settings.isJustified = true;
  const PhTextLayout even = phLayoutText(_font, text, settings);
  EXPECT_EQ(linesOf(even), linesOf(ragged));
  ASSERT_EQ(linesOf(even), (Lines{U"hello hello hello", U"hello hello"}));
  const float more = (hello * 4.0f - hello * 3.0f - space * 2.0f) / 2.0f;
  ASSERT_GT(more, 0.1f);
  // Letters of a word stay as they are, and so does the last line.
  EXPECT_NEAR(even.glyphs[4].x, ragged.glyphs[4].x, 1e-4f);
  EXPECT_NEAR(even.glyphs[6].x, ragged.glyphs[6].x + more, 1e-4f);
  EXPECT_NEAR(even.glyphs[12].x, ragged.glyphs[12].x + more * 2.0f, 1e-4f);
  EXPECT_NEAR(even.glyphs[16].x, ragged.glyphs[16].x + more * 2.0f, 1e-4f);
  for (size_t i = 17; i < even.glyphs.size(); ++i)
    EXPECT_FLOAT_EQ(even.glyphs[i].x, ragged.glyphs[i].x);

  // The last of each paragraph, aligned as it is; and one word is no line.
  settings.align = PhTextAlign::Right;
  const PhTextLayout two =
      phLayoutText(_font, "hello\nhello hello hello hello", settings);
  EXPECT_NEAR(two.glyphs[0].x, ragged.glyphs[0].x + hello * 3.0f, 1e-4f);
  EXPECT_NEAR(two.glyphs[5].x, ragged.glyphs[0].x, 1e-4f);
  settings.wrapLength = hello * 1.5f;
  settings.align = PhTextAlign::Center;
  EXPECT_NEAR(phLayoutText(_font, "hello hello", settings).glyphs[0].x,
              ragged.glyphs[0].x + hello * 0.25f, 1e-4f);
  // Without a length there is nothing to fill.
  settings.wrapLength = 0.0f;
  EXPECT_FLOAT_EQ(phLayoutText(_font, text, settings).width,
                  phLayoutText(_font, text).width);
}

TEST_F(PhJapaneseTextTest, WhatALineMissesGoesBetweenItsLetters) {
  for (const bool isDown : {false, true}) {
    SCOPED_TRACE(isDown);
    PhTextSettings settings = isDown ? down(4.6f) : wrapped(4.6f);
    settings.isJustified = true;
    const auto along = [&](const PhPositionedGlyph &glyph) {
      return isDown ? glyph.along : glyph.x;
    };
    const PhTextLayout even = phLayoutText(_font, "春夏秋冬春夏", settings);
    ASSERT_EQ(linesOf(even), (Lines{U"春夏秋冬", U"春夏"}));
    for (size_t i = 1; i < 4; ++i)
      EXPECT_NEAR(along(even.glyphs[i]) - along(even.glyphs[i - 1]), 1.2f,
                  1e-4f);
    EXPECT_NEAR(along(even.glyphs[5]) - along(even.glyphs[4]), 1.0f, 1e-4f);
    // Two that are one stay so, a word does, and what sets the line in.
    const PhTextLayout dots = phLayoutText(_font, "春……冬春夏", settings);
    ASSERT_EQ(linesOf(dots), (Lines{U"春……冬", U"春夏"}));
    EXPECT_NEAR(along(dots.glyphs[2]) - along(dots.glyphs[1]), 1.0f, 1e-4f);
    EXPECT_NEAR(along(dots.glyphs[3]) - along(dots.glyphs[2]), 1.3f, 1e-4f);
    const PhTextLayout in = phLayoutText(_font, "　春夏秋冬", settings);
    ASSERT_EQ(linesOf(in), (Lines{U"　春夏秋", U"冬"}));
    EXPECT_NEAR(along(in.glyphs[1]) - along(in.glyphs[0]), 1.0f, 1e-4f);
    EXPECT_NEAR(along(in.glyphs[2]) - along(in.glyphs[1]), 1.3f, 1e-4f);
  }
}

// ── Punctuation ─────────────────────────────────────────────────────────────

TEST_F(PhJapaneseTextTest, BracketsHaveNoEmptyHalvesWhereTheyMeet) {
  for (const bool isDown : {false, true}) {
    SCOPED_TRACE(isDown);
    PhTextSettings settings = isDown ? down() : PhTextSettings();
    const auto length = [&](const std::string &text) {
      const PhTextLayout layout = phLayoutText(_font, text, settings);
      return isDown ? layout.height : layout.width;
    };
    EXPECT_NEAR(length("「春」「夏」"), 6.0f, 1e-4f);
    settings.closesUp = true;
    EXPECT_NEAR(length("「春」「夏」"), 4.5f, 1e-4f);
    EXPECT_NEAR(length("「春。」、（夏）"), 5.5f, 1e-4f);
    EXPECT_NEAR(length("『「春」』"), 3.0f, 1e-4f);
    // Between letters they are as wide as those.
    EXPECT_NEAR(length("春、夏「秋」冬"), 7.0f, 1e-4f);
    EXPECT_NEAR(length("春・夏！"), 4.0f, 1e-4f);
    // The first is where the text begins, and the next where that ends.
    const PhTextLayout layout = phLayoutText(_font, "「春」夏", settings);
    const auto along = [&](size_t i) {
      const auto middle = middleOf(layout.glyphs[i]);
      return isDown ? -middle.y() : middle.x();
    };
    EXPECT_GT(along(0), 0.0f);
    EXPECT_LT(along(0), 0.5f);
    EXPECT_NEAR(along(1), 1.0f, 0.06f);
    EXPECT_GT(along(2), 1.5f);
    EXPECT_LT(along(2), 2.0f);
    EXPECT_NEAR(along(3), 3.0f, 0.06f);

    // There is room for more in a line.
    settings = isDown ? down(3.5f) : wrapped(3.5f);
    EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋」冬", settings)),
              (Lines{U"春夏", U"秋」冬"}));
    EXPECT_EQ(linesOf(phLayoutText(_font, "春夏「秋冬", settings)),
              (Lines{U"春夏", U"「秋冬"}));
    settings.closesUp = true;
    EXPECT_EQ(linesOf(phLayoutText(_font, "春夏秋」冬", settings)),
              (Lines{U"春夏秋」", U"冬"}));
    EXPECT_EQ(linesOf(phLayoutText(_font, "「春夏秋冬", settings)),
              (Lines{U"「春夏秋", U"冬"}));
    // A line that is to be filled is so to where the bracket ends.
    settings.wrapLength = 3.75f;
    settings.isJustified = true;
    const PhTextLayout filled = phLayoutText(_font, "春夏秋」冬", settings);
    EXPECT_NEAR(isDown ? filled.glyphs[3].along : filled.glyphs[3].x, 3.25f,
                0.06f);
  }
}

TEST_F(PhFontTest, WhatIsNarrowStaysAsItIs) {
  PhTextSettings settings;
  const PhTextLayout before = phLayoutText(_font, "(a), [b].", settings);
  settings.closesUp = settings.hangs = true;
  const PhTextLayout after = phLayoutText(_font, "(a), [b].", settings);
  EXPECT_FLOAT_EQ(after.width, before.width);
  for (size_t i = 0; i < before.glyphs.size(); ++i)
    EXPECT_FLOAT_EQ(after.glyphs[i].x, before.glyphs[i].x);
}

TEST_F(PhJapaneseTextTest, AFullStopStandsBeyondTheEndOfALine) {
  for (const bool isDown : {false, true}) {
    SCOPED_TRACE(isDown);
    PhTextSettings settings = isDown ? down(3.0f) : wrapped(3.0f);
    const auto lines = [&](const std::string &text) {
      return linesOf(phLayoutText(_font, text, settings));
    };
    EXPECT_EQ(lines("春夏秋、冬"), (Lines{U"春夏", U"秋、冬"}));
    settings.hangs = true;
    settings.align = PhTextAlign::Right;
    const PhTextLayout layout = phLayoutText(_font, "春夏秋、冬", settings);
    ASSERT_EQ(linesOf(layout), (Lines{U"春夏秋、", U"冬"}));
    EXPECT_NEAR(isDown ? layout.height : layout.width, 3.0f, 1e-4f);
    const float wanted[] = {0.0f, 1.0f, 2.0f, 3.0f, 2.0f};
    for (size_t i = 0; i < 5; ++i)
      EXPECT_NEAR(layout.glyphs[i].along + (isDown   ? 0.0f
                                            : i == 4 ? 2.0f
                                                     : 0),
                  wanted[i], 1e-4f)
          << i;
    // One at the end of the text does, and one by itself in the middle.
    EXPECT_EQ(lines("春夏秋。"), (Lines{U"春夏秋。"}));
    EXPECT_EQ(lines("春夏秋。\n冬"), (Lines{U"春夏秋。", U"冬"}));
    EXPECT_EQ(lines("春夏、秋"), (Lines{U"春夏、", U"秋"})) << "it has room";
    // Not with something that has to stay with it, nor what is no such one.
    EXPECT_EQ(lines("春夏秋。」冬"), (Lines{U"春夏", U"秋。」", U"冬"}));
    EXPECT_EQ(lines("春夏秋」冬"), (Lines{U"春夏", U"秋」冬"}));

    settings.align = PhTextAlign::Left;
    settings.wrapLength = 3.5f;
    settings.isJustified = true;
    const PhTextLayout even = phLayoutText(_font, "春夏秋、冬春", settings);
    ASSERT_EQ(linesOf(even), (Lines{U"春夏秋、", U"冬春"}));
    EXPECT_NEAR(even.glyphs[1].along, 1.25f, 1e-4f);
    EXPECT_NEAR(even.glyphs[2].along, 2.5f, 1e-4f);
    EXPECT_NEAR(even.glyphs[3].along, 3.5f, 1e-4f);
    // Half of it is all there is of it, and that fits.
    settings.closesUp = true;
    const PhTextLayout half = phLayoutText(_font, "春夏秋、冬春", settings);
    ASSERT_EQ(linesOf(half), (Lines{U"春夏秋、", U"冬春"}));
    EXPECT_NEAR(half.glyphs[3].along, 3.0f, 1e-4f);
  }
}

// ── Ruby ────────────────────────────────────────────────────────────────────

TEST(PhRubyTest, IsReadAsJapaneseTextHasIt) {
  using Rubies = std::vector<PhRuby>;
  const auto read = [](std::u32string_view text) {
    PhRubyText all = phReadRuby(phFromCodePoints(text));
    return std::pair(phCodePoints(all.text), std::move(all.rubies));
  };
  EXPECT_EQ(
      read(U"この漢字《かんじ》を"),
      std::pair(std::u32string(U"この漢字を"), Rubies{{2, 2, U"かんじ"}}));
  EXPECT_EQ(read(U"春《はる》夏《なつ》"),
            std::pair(std::u32string(U"春夏"),
                      Rubies{{0, 1, U"はる"}, {1, 1, U"なつ"}}));
  // From the bar on, whatever that is.
  EXPECT_EQ(read(U"お｜好み焼き《このみやき》、|Tokyo《とうきょう》"),
            std::pair(std::u32string(U"お好み焼き、Tokyo"),
                      Rubies{{1, 4, U"このみやき"}, {6, 5, U"とうきょう"}}));
  EXPECT_EQ(read(U"東｜京《きょう》\n人々《ひとびと》"),
            std::pair(std::u32string(U"東京\n人々"),
                      Rubies{{1, 1, U"きょう"}, {3, 2, U"ひとびと"}}));
  // None of these is one.
  for (const std::u32string_view text :
       {U"あ《い》", U"漢字《》", U"漢字《かん", U"漢字《か\nんじ》", U"《題》",
        U"a|b", U"漢字《《点》", U"漢\n《かん》", U"春《はる》《なつ》"})
    if (text != U"春《はる》《なつ》")
      EXPECT_EQ(read(text), std::pair(std::u32string(text), Rubies{}))
          << phFromCodePoints(text);
    else
      EXPECT_EQ(read(text), std::pair(std::u32string(U"春《なつ》"),
                                      Rubies{{0, 1, U"はる"}}));
  // Dots, in two of the brackets.
  EXPECT_EQ(read(U"春《《夏と秋》》冬《ふゆ》"),
            std::pair(std::u32string(U"春夏と秋冬"),
                      Rubies{{1, 3, U"", true}, {4, 1, U"ふゆ"}}));
  for (const std::u32string_view text :
       {U"《《》》", U"春《《夏》", U"《《春\n》》"})
    EXPECT_EQ(read(text), std::pair(std::u32string(text), Rubies{}))
        << phFromCodePoints(text);
  // Phrases are parted by nothing that is seen.
  EXPECT_EQ(read(U"漢字《かん\u200Bじ》"),
            std::pair(std::u32string(U"漢字"), Rubies{{0, 2, U"かんじ"}}));
  EXPECT_EQ(
      read(U"この｜ab\u200B《えい》c"),
      std::pair(std::u32string(U"このab\u200Bc"), Rubies{{2, 2, U"えい"}}));
}

TEST_F(PhJapaneseTextTest, RubyIsOverItsLetters) {
  const auto laidOut = [&](const std::string &written,
                           PhTextSettings settings = {}) {
    const PhRubyText text = phReadRuby(written);
    settings.rubies = text.rubies;
    return phLayoutText(_font, text.text, settings);
  };
  // As they are read: a letter, and then what is at it.
  const PhTextLayout across = laidOut("は春夏《しゅん》冬");
  std::vector<PhPositionedGlyph> letters, small;
  for (const PhPositionedGlyph &glyph : across.glyphs)
    (glyph.isRuby ? small : letters).push_back(glyph);
  ASSERT_EQ(letters.size(), 4u);
  ASSERT_EQ(small.size(), 3u);
  EXPECT_FLOAT_EQ(across.width, 4.0f);
  // Three half letters over two whole ones: a sixth between two of them.
  EXPECT_NEAR(middleOf(small[0]).x(), 1.0f + 1.0f / 3.0f, 0.06f);
  EXPECT_NEAR(middleOf(small[2]).x(), 3.0f - 1.0f / 3.0f, 0.06f);
  for (const PhPositionedGlyph &glyph : small) {
    EXPECT_FLOAT_EQ(glyph.shape[0], 0.5f);
    EXPECT_FLOAT_EQ(glyph.advance, 0.0f);
    EXPECT_GT(middleOf(glyph).y(), 0.88f);
    EXPECT_LT(middleOf(glyph).y(), across.top);
  }
  EXPECT_EQ(small[0].codepoint, U'し');
  EXPECT_EQ(small[0].cluster, 1u);
  EXPECT_EQ(small[2].cluster, 2u);
  EXPECT_FALSE(across.glyphs[1].isRuby);
  EXPECT_TRUE(across.glyphs[2].isRuby);
  // There is room for it, over the first line and between two.
  EXPECT_GE(across.top, 1.38f - 1e-5f);
  const PhTextLayout lines = laidOut("春\n春《はる》");
  EXPECT_NEAR(-lines.glyphs[1].baseline,
              std::max(_font.metrics().lineHeight, 1.5f), 1e-5f);
  EXPECT_FLOAT_EQ(laidOut("春").top, _font.metrics().ascent);

  // One that is longer moves its letters apart, a word as one.
  const PhTextLayout longer = laidOut("あ志《こころざし》い");
  EXPECT_NEAR(longer.width, 4.5f, 1e-4f);
  EXPECT_NEAR(middleOf(longer.glyphs[1]).x(), 2.25f, 0.06f);
  const float word = phLayoutText(_font, "ab").width;
  const PhTextLayout latin = laidOut("｜ab《ああああああ》c");
  EXPECT_NEAR(latin.glyphs.back().x - phLayoutText(_font, "c").glyphs.back().x,
              3.0f, 1e-4f);
  EXPECT_NEAR(latin.glyphs[0].x - phLayoutText(_font, "ab").glyphs[0].x,
              1.5f - word * 0.5f, 1e-4f);

  // To the right of lines that go down, from top to bottom.
  const PhTextLayout along = laidOut("は春夏《しゅん》冬", down());
  small.clear();
  for (const PhPositionedGlyph &glyph : along.glyphs)
    if (glyph.isRuby)
      small.push_back(glyph);
  ASSERT_EQ(small.size(), 3u);
  EXPECT_FLOAT_EQ(along.height, 4.0f);
  EXPECT_NEAR(middleOf(small[0]).y(), -(1.0f + 1.0f / 3.0f), 0.06f);
  EXPECT_NEAR(middleOf(small[2]).y(), -(3.0f - 1.0f / 3.0f), 0.06f);
  for (const PhPositionedGlyph &glyph : small) {
    EXPECT_TRUE(glyph.shape[0] == 0.5f && glyph.shape[1] == 0.0f);
    EXPECT_GT(middleOf(glyph).x(), glyph.baseline + 0.5f);
    EXPECT_LT(middleOf(glyph).x(), along.width);
  }
  EXPECT_FLOAT_EQ(small[0].along, 1.0f);
}

TEST_F(PhJapaneseTextTest, EmphasisIsADotAtEachLetter) {
  for (const bool isDown : {false, true}) {
    SCOPED_TRACE(isDown);
    PhTextSettings settings = isDown ? down(3.0f) : wrapped(3.0f);
    const PhRubyText text = phReadRuby("あ《《春、i夏》》い");
    settings.rubies = text.rubies;
    const PhTextLayout layout = phLayoutText(_font, text.text, settings);
    settings.rubies = {};
    const PhTextLayout bare = phLayoutText(_font, text.text, settings);
    std::vector<PhPositionedGlyph> letters, dots;
    for (const PhPositionedGlyph &glyph : layout.glyphs)
      (glyph.isRuby ? dots : letters).push_back(glyph);
    // Each letter is where it was, in the same line, and what is none has none.
    ASSERT_EQ(letters.size(), bare.glyphs.size());
    for (size_t i = 0; i < letters.size(); ++i) {
      EXPECT_EQ(letters[i].line, bare.glyphs[i].line);
      EXPECT_FLOAT_EQ(letters[i].along, bare.glyphs[i].along);
    }
    ASSERT_EQ(dots.size(), 3u);
    const uint32_t wanted[] = {1, 3, 4};
    for (size_t i = 0; i < 3; ++i) {
      EXPECT_EQ(dots[i].cluster, wanted[i]);
      EXPECT_EQ(dots[i].codepoint, isDown ? U'﹅' : U'•');
      const PhPositionedGlyph &of = letters[wanted[i]];
      const PhVector2f middle = middleOf(dots[i]);
      EXPECT_NEAR(isDown ? -middle.y() : middle.x(),
                  of.along + of.advance * 0.5f, 0.01f);
      const float beside =
          isDown ? middle.x() - of.baseline - 0.5f
                 : middle.y() - of.baseline - PhFontFace::kSquareTop;
      EXPECT_GT(beside, 0.1f);
      EXPECT_LT(beside, 0.27f);
    }
  }
}

TEST_F(PhJapaneseTextTest, RubyStaysWithItsLetters) {
  const auto laidOut = [&](const std::string &written,
                           PhTextSettings settings) {
    const PhRubyText text = phReadRuby(written);
    settings.rubies = text.rubies;
    return phLayoutText(_font, text.text, settings);
  };
  const auto letters = [](const PhTextLayout &layout) {
    Lines lines(layout.lineCount);
    for (const PhPositionedGlyph &glyph : layout.glyphs)
      if (!glyph.isRuby)
        lines[glyph.line] += glyph.codepoint;
    return lines;
  };
  // Not in two lines, but where they are too long for one.
  EXPECT_EQ(letters(laidOut("あい春夏《はるなつ》う", wrapped(3))),
            (Lines{U"あい", U"春夏う"}));
  const PhTextLayout parted = laidOut("春夏秋冬《しき》う", wrapped(3));
  EXPECT_EQ(letters(parted), (Lines{U"春夏秋", U"冬う"}));
  for (const PhPositionedGlyph &glyph : parted.glyphs)
    if (glyph.isRuby)
      EXPECT_EQ(glyph.line, 0);
  // As long as its ruby makes it.
  EXPECT_EQ(letters(laidOut("あ志《こころざし》い", wrapped(4))),
            (Lines{U"あ志", U"い"}));

  // What a line misses is not put between them, nor between it and them.
  PhTextSettings settings = wrapped(4.6f);
  settings.isJustified = true;
  const PhTextLayout even = laidOut("あ春夏《はるなつ》う冬冬", settings);
  ASSERT_EQ(letters(even), (Lines{U"あ春夏う", U"冬冬"}));
  std::vector<PhPositionedGlyph> large, small;
  for (const PhPositionedGlyph &glyph : even.glyphs)
    (glyph.isRuby ? small : large).push_back(glyph);
  EXPECT_NEAR(large[1].x - large[0].x, 1.3f, 1e-4f);
  EXPECT_NEAR(large[2].x - large[1].x, 1.0f, 1e-4f);
  EXPECT_NEAR(large[3].x - large[2].x, 1.3f, 1e-4f);
  EXPECT_NEAR(middleOf(small[0]).x(), 1.3f + 0.25f, 0.06f);
  EXPECT_NEAR(middleOf(small[3]).x(), 3.3f - 0.25f, 0.06f);
  // Letters that are set apart have it where they then are.
  settings = {};
  settings.letterSpacing = 0.5f;
  const PhTextLayout apart = laidOut("春夏《はるなつ》", settings);
  small.clear();
  for (const PhPositionedGlyph &glyph : apart.glyphs)
    if (glyph.isRuby)
      small.push_back(glyph);
  EXPECT_NEAR(middleOf(small[0]).x(), 0.3125f, 0.06f);
  EXPECT_NEAR(middleOf(small[3]).x(), 2.5f - 0.3125f, 0.06f);
}

TEST_F(PhFontTest, AFontWithoutSuchLinesHasThemToo) {
  // None of these has what a font says of them, nor brackets for them.
  PhTextSettings settings;
  settings.isVertical = true;
  const PhTextLayout text = phLayoutText(_font, "\u00A9\u2122\nab", settings);
  ASSERT_EQ(text.glyphs.size(), 4u);
  EXPECT_FLOAT_EQ(text.glyphs[0].advance, 1.0f);
  EXPECT_FLOAT_EQ(text.glyphs[1].y, text.glyphs[0].y - 1.0f);
  EXPECT_NEAR(text.glyphs[0].x +
                  _font.glyphMetrics(text.glyphs[0].glyph).advance * 0.5f,
              text.glyphs[0].baseline, 1e-5f);
  EXPECT_FLOAT_EQ(text.glyphs[2].shape[1], -1.0f);
}

TEST(PhTextDownTest, ALetterMadeOfPartsIsWhereTheOthersAre) {
  // Of this font most are, and each has the place of one of its parts.
  PhFontFace font;
  if (!font.open("/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf"))
    GTEST_SKIP() << "no Droid Sans Fallback on host";
  PhTextSettings settings;
  settings.isVertical = true;
  const PhTextLayout text = phLayoutText(font, "吾輩は猫", settings);
  ASSERT_EQ(text.glyphs.size(), 4u);
  for (const PhPositionedGlyph &glyph : text.glyphs)
    EXPECT_NEAR(glyph.y + glyph.along, -0.86f, 0.02f) << glyph.cluster;
}

} // namespace
