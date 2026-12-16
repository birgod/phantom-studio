#include "ai/PhTextChunker.hpp"

#include <format>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

size_t characters(const std::string &text) {
  size_t count = 0;
  for (const char c : text)
    count += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  return count;
}

} // namespace

TEST(PhTextChunker, ShortTextIsOnePieceAndNothingIsNone) {
  EXPECT_EQ(phChunkText("  the cat sat  \n"),
            std::vector<std::string>{"the cat sat"});
  EXPECT_TRUE(phChunkText("").empty());
  EXPECT_TRUE(phChunkText(" \n\n \t").empty());
}

TEST(PhTextChunker, CutsAtSentencesWithinTheSize) {
  const auto chunks = phChunkText(
      "The cat sat on the mat. The dog ran in the park. The car drove off.",
      {.size = 30, .overlap = 0});
  EXPECT_EQ(chunks, (std::vector<std::string>{"The cat sat on the mat.",
                                              "The dog ran in the park.",
                                              "The car drove off."}));
}

// Counted in characters, cut at 。, each piece starting with the end of the
// one before so a sentence cut off is whole in one of them.
TEST(PhTextChunker, JapaneseByCharactersWithOverlap) {
  std::string text;
  for (int i = 0; i < 100; ++i)
    text += std::format("これは{}番目の文です。", i);
  const auto chunks = phChunkText(text, {.size = 100, .overlap = 20});
  ASSERT_GT(chunks.size(), 10u);
  for (size_t i = 0; i < chunks.size(); ++i) {
    EXPECT_LE(characters(chunks[i]), 100u) << chunks[i];
    EXPECT_TRUE(chunks[i].ends_with("。")) << chunks[i];
    if (i == 0)
      continue;
    // The last sentence of the one before.
    const std::string &before = chunks[i - 1];
    const size_t last = before.rfind("これは");
    EXPECT_TRUE(chunks[i].starts_with(before.substr(last))) << chunks[i];
  }
  EXPECT_NE(chunks.back().find("これは99番目の文です。"), std::string::npos);
}

TEST(PhTextChunker, AHeadingStartsAPiece) {
  const auto chunks =
      phChunkText("# Cats\n\nThey sit.\n# Dogs\n\nThey run about.",
                  {.size = 25, .overlap = 0});
  EXPECT_EQ(chunks, (std::vector<std::string>{"# Cats\n\nThey sit.",
                                              "# Dogs\n\nThey run about."}));
}

TEST(PhTextChunker, AWordLongerThanThePieceIsCutWithinIt) {
  const std::string word = "あいうえおかきくけこさしすせそたちつてとなにぬねの";
  const auto chunks = phChunkText(word, {.size = 10, .overlap = 0});
  ASSERT_EQ(chunks.size(), 3u);
  EXPECT_EQ(characters(chunks[0]), 10u);
  EXPECT_EQ(characters(chunks[2]), 5u);
}
