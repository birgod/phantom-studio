#include <font/PhFontSystem.hpp>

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
