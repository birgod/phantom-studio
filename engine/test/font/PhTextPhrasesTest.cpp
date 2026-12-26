#include "font/PhTextPhrases.hpp"

#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace {

// With a bar where a phrase begins.
std::u32string parted(std::u32string_view text) {
  std::u32string out;
  const auto starts = phPhraseStarts(text);
  size_t next = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (next < starts.size() && starts[next] == i) {
      out += U'|';
      ++next;
    }
    out += text[i];
  }
  EXPECT_EQ(next, starts.size()) << "in order, and each once";
  return out;
}

} // namespace

// As BudouX's own parser parts them.
TEST(PhTextPhrases, AJapaneseTextIsPartedByItsPhrases) {
  for (const std::u32string_view text : {
           U"今日は|天気が|いいですね",
           U"東京都庁の|所在地",
           U"あなたの|毎日を、|もっと|楽しく。",
           U"最新の|モーショングラフィックス",
           U"これからの|働き方を|考える",
           U"株式会社ファントム2026年春の|新作発表会",
           U"想いを|かたちに",
           U"ご応募お待ちしております",
           U"人工知能が|変える|未来",
           U"100年先も、|この|街と。",
           U"これ以上|利用する|場合は|教えてください。",
           U"目指すのは|あらゆる|人に|便利な|ソフトウェア",
       }) {
    std::u32string plain(text);
    std::erase(plain, U'|');
    EXPECT_EQ(parted(plain), text);
  }
}

TEST(PhTextPhrases, BracketsAndMarksStayWithTheirWords) {
  EXPECT_EQ(parted(U"「ありがとう」を伝えたい"), U"「ありがとう」を|伝えたい");
  EXPECT_EQ(parted(U"夏だ!海だ!セールだ!"), U"夏だ!|海だ!|セールだ!");
  EXPECT_EQ(parted(U"夏だ！？海だ！！"), U"夏だ！？|海だ！！");
  EXPECT_EQ(parted(U"「はい。」と「いいえ。」"), U"「はい。」と|「いいえ。」");
  EXPECT_EQ(parted(U"それでいい、と言われた。"), U"それで|いい、と|言われた。");
  EXPECT_EQ(parted(U"定価１，０００円"), U"定価１，０００円");
}

TEST(PhTextPhrases, NoPhraseIsASingleHiragana) {
  EXPECT_EQ(parted(U"はい"), U"はい");
  EXPECT_EQ(parted(U"「はい」と答える"), U"「はい」と|答える");
}

TEST(PhTextPhrases, SpacesPartATextByThemselves) {
  const std::u32string none;
  for (const std::u32string_view text :
       {U"", U" ", U"Hello, world! Again.", U"さあ", U"さあ\nはい",
        U"はい　いいえ", U"3.14!5"})
    EXPECT_TRUE(phPhraseStarts(text).empty());
  // Each side as if it stood alone.
  EXPECT_EQ(parted(U"今日は天気が Hello 今日は天気が"),
            U"今日は|天気が Hello 今日は|天気が");
  // Chinese is parted only where it is certain.
  EXPECT_EQ(parted(U"今天是晴天，我们出去吧。"), U"今天是晴天，|我们出去吧。");
}

TEST(PhTextPhrases, ATextSaysOtherwise) {
  EXPECT_EQ(parted(U"今日は\u2060天気がいい"), U"今日は\u2060天気が|いい");
  EXPECT_EQ(parted(U"新作\u200B発表会です"), U"新作\u200B発表会です")
      << "a space, though not to be seen";
  EXPECT_TRUE(phPhraseStarts(U"\u2060\u2060").empty());
  // The rest is parted as it was.
  EXPECT_EQ(parted(U"今日は天気\u200Bがいい"), U"今日は|天気\u200Bが|いい");
  EXPECT_EQ(parted(U"最新の\u200Bモーショングラフィックス"),
            U"最新の\u200Bモーショングラフィックス");
  EXPECT_EQ(parted(U"あなたの毎日を、もっと楽\u200Bしく。"),
            U"あなたの|毎日を、|もっと|楽\u200Bしく。");
}

TEST(PhTextPhrases, AnythingCanBeAsked) {
  std::u32string text;
  uint32_t state = 1;
  constexpr std::u32string_view kSome =
      U"あ漢ア、。「」!? \n\u200B\u2060aー\U0001F600\u3099";
  for (int i = 0; i < 20000; ++i) {
    state = state * 1664525u + 1013904223u;
    text += kSome[(state >> 16) % kSome.size()];
  }
  const auto starts = phPhraseStarts(text);
  EXPECT_FALSE(starts.empty());
  for (size_t i = 0; i < starts.size(); ++i) {
    ASSERT_LT(starts[i], text.size());
    ASSERT_GT(starts[i], i > 0 ? starts[i - 1] : 0u);
  }
}
