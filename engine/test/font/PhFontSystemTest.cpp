#include <font/PhFontFace.hpp>
#include <font/PhFontSystem.hpp>
#include <resource/font/PhSystemFontResource.hpp>

#include <string>

#include <gtest/gtest.h>

// Which of this computer's fonts is meant, and which has a letter.

TEST(PhFontSystemTest, AStyleSaysHowHeavyItIs) {
  EXPECT_EQ(PhFontSystem::weightOf("Regular"), 400);
  EXPECT_EQ(PhFontSystem::weightOf(""), 400);
  EXPECT_EQ(PhFontSystem::weightOf("Bold Italic"), 700);
  EXPECT_EQ(PhFontSystem::weightOf("Semi Bold"), 600);
  EXPECT_EQ(PhFontSystem::weightOf("ExtraLight"), 200);
  EXPECT_EQ(PhFontSystem::weightOf("W6"), 600);
  EXPECT_EQ(PhFontSystem::weightOf("Black"), 900);
}

TEST(PhFontSystemTest, EveryFontIsFoundByItsPostScriptName) {
  const auto &fonts = PhFontSystem::listFonts();
  if (fonts.empty())
    GTEST_SKIP() << "no fonts on this computer";
  for (const PhFontFaceInfo &font : fonts) {
    if (font.postScriptName.empty())
      continue;
    const auto found = PhFontSystem::find(font.postScriptName);
    ASSERT_TRUE(found);
    EXPECT_EQ(found->postScriptName, font.postScriptName);
  }
}

TEST(PhFontSystemTest, AFamilyIsFoundHoweverItIsWritten) {
  const auto arial = PhFontSystem::find("", "Arial", "Bold");
  if (!arial || arial->family != "Arial" || arial->weight < 600)
    GTEST_SKIP() << "no Arial Bold on this computer";
  for (const char *name : {"Arial-BoldMT", "Arial-Bold", "arial-bold"})
    EXPECT_EQ(PhFontSystem::find(name)->postScriptName, arial->postScriptName)
        << name;
  // The nearest weight, and one that leans.
  EXPECT_EQ(PhFontSystem::find("", "arial", "Black")->family, "Arial");
  EXPECT_TRUE(PhFontSystem::find("", "Arial", "Italic")->slanted);
  EXPECT_FALSE(PhFontSystem::find("", "Arial", "Regular")->slanted);
}

TEST(PhFontSystemTest, AFontSaysWhetherItHasJapanese) {
  const auto letter = PhFontSystem::findFor(U'\u3042');
  if (!letter)
    GTEST_SKIP() << "no font with Japanese on this computer";
  bool any = false;
  for (const PhFontFaceInfo &font : PhFontSystem::listFonts()) {
    any = any || font.hasJapanese;
    EXPECT_NE(font.localFamily, font.family);
    if (font.family == "Arial")
      EXPECT_FALSE(font.hasJapanese);
    // A Korean one has kana.
    if (font.family == "Malgun Gothic")
      EXPECT_FALSE(font.hasJapanese);
    // That of Windows lacks a single kanji of those in everyday use.
    if (font.family == "Yu Gothic" || font.family == "Noto Sans CJK JP" ||
        font.family == "Noto Serif JP")
      EXPECT_TRUE(font.hasJapanese) << font.family;
  }
  EXPECT_TRUE(any);
}

TEST(PhFontSystemTest, AFontThatIsNotThereComesToAnother) {
  if (PhFontSystem::listFonts().empty())
    GTEST_SKIP() << "no fonts on this computer";
  const auto found = PhFontSystem::find("NoSuchFont-Bold", "No Such Font");
  ASSERT_TRUE(found);
  EXPECT_FALSE(found->file.empty());
  EXPECT_TRUE(PhFontSystem::find(""));
  // A plain one, and as heavy.
  if (const auto arial = PhFontSystem::find("", "Arial", "Bold");
      arial && arial->family == "Arial")
    EXPECT_EQ(found->postScriptName, arial->postScriptName);
}

// On Windows and a Mac nothing says what "sans-serif" is, and any font at all
// came of it.
TEST(PhFontSystemTest, AKindOfFontComesToOneOfThatKind) {
  const auto isThere = [](const char *family) {
    const auto face = PhFontSystem::faceFor(family, "Bold");
    return face && face->family == family;
  };
  if (!isThere("Arial") || !isThere("Times New Roman"))
    GTEST_SKIP() << "without the usual fonts";
  for (const char *style : {"Regular", "Bold"}) {
    const auto plain = PhFontSystem::faceFor("sans-serif", style);
    const auto serif = PhFontSystem::faceFor("serif", style);
    ASSERT_TRUE(plain && serif);
    // Not by its name: many a font of a Mac has that in Japanese first.
    EXPECT_EQ(plain->weight, PhFontSystem::weightOf(style)) << plain->style;
    EXPECT_NE(plain->family, serif->family);
#ifdef _WIN32
    EXPECT_TRUE(plain->family == "Segoe UI" || plain->family == "Arial")
        << plain->family;
    EXPECT_EQ(serif->family, "Times New Roman");
#endif
  }
}

TEST(PhFontSystemTest, ALetterIsFoundInAFontThatHasIt) {
  if (!PhFontSystem::findFor(U'A'))
    GTEST_SKIP() << "no fonts on this computer";
  const auto none = PhFontSystem::findFor(U'\U0010fffe');
  EXPECT_FALSE(none) << "no letter at all, and " << none->file << " has it";
  const auto regular = PhFontSystem::findFor(U'\u3042');
  const auto bold = PhFontSystem::findFor(U'\u3042', 700);
  if (!regular || !bold)
    GTEST_SKIP() << "no font with Japanese on this computer";
  EXPECT_GE(bold->weight, regular->weight);
}

TEST(PhFontSystemTest, AFontIsTheOneMeantOfThoseInItsFile) {
  bool any = false;
  for (const PhFontFaceInfo &font : PhFontSystem::listFonts()) {
    const auto chosen = PhFontSystem::faceFor(font.family, font.style);
    ASSERT_TRUE(chosen);
    EXPECT_EQ(PhFontSystem::resolve(font.family, font.style), chosen->file);
    // Those of a collection; the numbers past it are of variable fonts.
    if (any || chosen->index <= 0 || chosen->index > 0xffff)
      continue;
    PhFontFace first, own;
    if (!first.open(chosen->file) || !own.open(chosen->file, chosen->index) ||
        first.glyphMetrics(U'W').advance == own.glyphMetrics(U'W').advance)
      continue;
    any = true;
    PhSystemFontResource resource;
    resource.setFamily(font.family);
    resource.setStyle(font.style);
    resource.load();
    EXPECT_FLOAT_EQ(resource.face()->glyphMetrics(U'W').advance,
                    own.glyphMetrics(U'W').advance)
        << font.family;
  }
  if (!any)
    GTEST_SKIP() << "no file with several fonts on this computer";
}
