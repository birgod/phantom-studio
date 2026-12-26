#include <core/PhCodePoints.hpp>
#include <core/PhImage.hpp>
#include <font/PhFontFace.hpp>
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
