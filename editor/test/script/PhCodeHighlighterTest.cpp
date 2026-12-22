#include "script/PhCodeHighlighter.hpp"

#include <QString>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Kind = PhCodeHighlighter::Kind;

// Go's, as a language would give it.
PhScriptSyntax goSyntax() {
  return {.keywords = {"func", "return", "nil"},
          .lineComment = "//",
          .blockCommentStart = "/*",
          .blockCommentEnd = "*/",
          .quotes = {"\"", "'"},
          .rawQuotes = {"`"}};
}

// Each token as "<kind>:<text>", for the expectations to read as the line.
std::vector<std::string> read(const QString &line, const PhScriptSyntax &syntax,
                              int &state) {
  std::vector<std::string> out;
  for (const auto &token : PhCodeHighlighter::tokens(line, syntax, state)) {
    const char *kind = token.kind == Kind::Keyword  ? "k"
                       : token.kind == Kind::String ? "s"
                       : token.kind == Kind::Number ? "n"
                                                    : "c";
    out.push_back(std::string(kind) + ":" +
                  line.mid(token.start, token.length).toStdString());
  }
  return out;
}

std::vector<std::string> read(const QString &line,
                              const PhScriptSyntax &syntax) {
  int state = PhCodeHighlighter::Plain;
  return read(line, syntax, state);
}

} // namespace

TEST(PhCodeHighlighterTest, KeywordsStringsNumbersAndCommentsAreTheirOwn) {
  EXPECT_EQ(read(R"(func f() string { return "a \"b\" c" + 'x' } // done)",
                 goSyntax()),
            (std::vector<std::string>{"k:func", "k:return", R"(s:"a \"b\" c")",
                                      "s:'x'", "c:// done"}));
  EXPECT_EQ(read("x := 3.5 + y2 * 0x1F", goSyntax()),
            (std::vector<std::string>{"n:3.5", "n:0x1F"}))
      << "a digit inside a name is the name's";
}

TEST(PhCodeHighlighterTest, AKeywordIsAWholeWord) {
  EXPECT_TRUE(read("function returned nilly", goSyntax()).empty());
  EXPECT_EQ(read("名前 := nil", goSyntax()),
            (std::vector<std::string>{"k:nil"}));
}

TEST(PhCodeHighlighterTest, WhatSpansLinesCarriesOn) {
  int state = PhCodeHighlighter::Plain;
  EXPECT_EQ(read("a /* one", goSyntax(), state),
            (std::vector<std::string>{"c:/* one"}));
  EXPECT_EQ(read("two */ return", goSyntax(), state),
            (std::vector<std::string>{"c:two */", "k:return"}));
  EXPECT_EQ(state, PhCodeHighlighter::Plain);

  EXPECT_EQ(read("s := `raw \\", goSyntax(), state),
            (std::vector<std::string>{"s:`raw \\"}));
  EXPECT_EQ(read("// not a comment` // one", goSyntax(), state),
            (std::vector<std::string>{"s:// not a comment`", "c:// one"}));
}

TEST(PhCodeHighlighterTest, TheLongerQuoteIsReadFirst) {
  const PhScriptSyntax python{.keywords = {"def"},
                              .lineComment = "#",
                              .quotes = {"\"", "'"},
                              .rawQuotes = {"'''", "\"\"\""}};
  int state = PhCodeHighlighter::Plain;
  EXPECT_EQ(read(R"(x = """doc "quoted")", python, state),
            (std::vector<std::string>{R"(s:"""doc "quoted")"}));
  EXPECT_EQ(read(R"(end""" # def)", python, state),
            (std::vector<std::string>{R"(s:end""")", "c:# def"}));
  EXPECT_EQ(read(R"(s = "" # empty)", python),
            (std::vector<std::string>{R"(s:"")", "c:# empty"}));
}

TEST(PhCodeHighlighterTest, NoSyntaxIsOneColour) {
  EXPECT_TRUE(read(R"(func "x" // y 1)", PhScriptSyntax{}).empty());
}
