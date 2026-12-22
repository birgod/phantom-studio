#include "script/PhCodeHighlighter.hpp"

#include <QColor>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QString>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <memory>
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

// The tokens of `before` as "<start>:<text>" in `line`.
std::vector<std::string> shifted(const QList<PhCodeToken> &tokens,
                                 const QString &before, const QString &line) {
  std::vector<std::string> out;
  for (const auto &token : PhCodeHighlighter::shifted(tokens, before, line))
    out.push_back(std::to_string(token.start) + ":" +
                  line.mid(token.start, token.length).toStdString());
  return out;
}

const QColor kType("#111111"), kVariable("#222222"), kComment("#333333"),
    kKeyword("#444444");

QVariantMap colors() {
  return {{"type", kType},
          {"variable", kVariable},
          {"comment", kComment},
          {"keyword", kKeyword}};
}

// The coloured parts of a line of `document`, as "<text>=<colour>".
std::vector<std::string> painted(const QTextDocument &document, int line) {
  const QTextBlock block = document.findBlockByNumber(line);
  std::vector<std::string> out;
  for (const auto &range : block.layout()->formats())
    out.push_back(block.text().mid(range.start, range.length).toStdString() +
                  "=" + range.format.foreground().color().name().toStdString());
  return out;
}

using Lines = std::vector<std::string>;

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

TEST(PhCodeTokensTest, AnAnswerIsReadByTheServersOwnNames) {
  const PhArchive legend = PhArchive::fromJson(
      R"({"tokenTypes":["keyword","selfParameter","variable","builtinType"],
          "tokenModifiers":["async","readonly","defaultLibrary"]})");
  const PhArchive data = PhArchive::fromJson(R"([
      0,0,3,0,0,  0,4,4,1,0,  0,5,2,3,0,
      2,1,5,2,0,  0,6,5,2,2,  0,6,3,2,6,
      1,0,4,9,0])");
  const PhCodeTokens tokens = PhCodeTokens::fromLsp(legend, data);
  ASSERT_EQ(tokens.lines.size(), 3) << "a type it did not name is no token";
  EXPECT_EQ(tokens.lines[0],
            (QList<PhCodeToken>{{4, 4, Kind::Keyword}, {9, 2, Kind::Type}}))
      << "its keywords are the syntax's to colour";
  EXPECT_TRUE(tokens.lines[1].isEmpty());
  EXPECT_EQ(tokens.lines[2], (QList<PhCodeToken>{{1, 5, Kind::Variable},
                                                 {7, 5, Kind::Constant}}))
      << "a constant of the language itself is one of its words";
}

TEST(PhCodeHighlighterTest, TokensFollowTheLineAsItIsEdited) {
  const QString line = "angle := speed * delta";
  const QList<PhCodeToken> tokens = {
      {0, 5, Kind::Variable}, {9, 5, Kind::Variable}, {17, 5, Kind::Variable}};
  EXPECT_EQ(shifted(tokens, line, "\tangle := speed * delta"),
            (Lines{"1:angle", "10:speed", "18:delta"}));
  EXPECT_EQ(shifted(tokens, line, "angle := speeds2 * delta"),
            (Lines{"0:angle", "9:speeds2", "19:delta"}))
      << "a name typed on is still the name";
  EXPECT_EQ(shifted(tokens, line, "angle := sp(eed * delta"),
            (Lines{"0:angle", "9:sp", "18:delta"}));
  EXPECT_EQ(shifted(tokens, line, "angle := 3 * delta"),
            (Lines{"0:angle", "13:delta"}))
      << "one typed over is gone";
  EXPECT_TRUE(shifted(tokens, line, "").empty());
}

TEST(PhCodeHighlighterTest, WhatTheServerSaysGoesOverTheSyntax) {
  QTextDocument document;
  // Without a layout, as a view gives it, a document does not tell of edits.
  document.documentLayout();
  document.setPlainText("Spinner angle x\nangle");
  PhCodeHighlighter highlighter;
  highlighter.setColors(colors());
  highlighter.setDocument(&document);
  // Qt colours a new document from the event loop, and no edit before that.
  QCoreApplication::processEvents();
  PhCodeTokens tokens;
  tokens.lines = {{{0, 7, Kind::Type}, {8, 5, Kind::Variable}},
                  {{0, 5, Kind::Variable}}};
  highlighter.setSemanticTokens(tokens);
  EXPECT_EQ(painted(document, 0), (Lines{"Spinner=#111111", "angle=#222222"}));

  // A line put before them takes nothing from them.
  QTextCursor(&document).insertText("angle\n");
  EXPECT_EQ(painted(document, 1), (Lines{"Spinner=#111111", "angle=#222222"}));
  EXPECT_EQ(painted(document, 2), (Lines{"angle=#222222"}));

  // Nor does one broken in the middle.
  QTextCursor cursor(document.findBlockByNumber(1));
  cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 7);
  cursor.insertText("\n");
  EXPECT_EQ(painted(document, 1), (Lines{"Spinner=#111111"}));
  EXPECT_EQ(painted(document, 2), (Lines{"angle=#222222"}));
  EXPECT_EQ(painted(document, 3), (Lines{"angle=#222222"}));

  highlighter.setSemanticTokens({});
  for (int line = 0; line < document.blockCount(); ++line)
    EXPECT_TRUE(painted(document, line).empty()) << line;
}

// Catches the tokens being lost between the model and the highlighter: QML
// binds one to the other.
TEST(PhCodeHighlighterTest, TokensPassThroughABinding) {
  PhCodeHighlighter from;
  PhCodeTokens tokens;
  tokens.lines = {{{1, 2, Kind::Type}}};
  QQmlEngine engine;
  engine.rootContext()->setContextProperty("from", &from);
  QQmlComponent component(&engine);
  component.setData("import Phantom\nPhCodeHighlighter { semanticTokens: "
                    "from.semanticTokens; colors: from.colors }",
                    {});
  std::unique_ptr<QObject> made(component.create());
  const auto *to = qobject_cast<PhCodeHighlighter *>(made.get());
  ASSERT_TRUE(to) << component.errorString().toStdString();
  from.setSemanticTokens(tokens);
  from.setColors(colors());
  EXPECT_EQ(to->semanticTokens(), tokens);
  EXPECT_EQ(to->colors().value("type").value<QColor>(), kType);
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
