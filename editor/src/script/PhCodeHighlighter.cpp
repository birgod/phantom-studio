#include "script/PhCodeHighlighter.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QQmlEngine>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextDocument>
#include <algorithm>

namespace {

bool startsAt(const QString &line, int at, const std::string &token) {
  return !token.empty() &&
         QStringView(line).mid(at).startsWith(QString::fromStdString(token));
}

bool isWordChar(QChar c) { return c.isLetterOrNumber() || c == u'_'; }

// The semantic tokens of a line, and the text they were found in. With the
// line, so that they go where it goes.
class SemanticLine : public QTextBlockUserData {
public:
  SemanticLine(const QString &text, const QList<PhCodeToken> &tokens)
      : text(text), tokens(tokens) {}

  QString text;
  QList<PhCodeToken> tokens;
};

// Those of `block` as its text is now.
QList<PhCodeToken> semanticTokensOf(const QTextBlock &block) {
  // A line broken in two leaves its data with the first half, which is an
  // empty line when it was broken at its start: the rest is looked for in the
  // line above that was there, past what was put between them. Not far: a new
  // text has none to find.
  constexpr int kFurthest = 64;
  QTextBlock from = block;
  for (int i = 0; i < kFurthest && from.isValid() && !from.userData(); ++i)
    from = from.previous();
  if (!from.isValid() || !from.userData())
    return {};
  const auto *line = static_cast<const SemanticLine *>(from.userData());
  if (from != block && !line->text.endsWith(block.text()))
    return {};
  return PhCodeHighlighter::shifted(line->tokens, line->text, block.text());
}

QString colorName(PhCodeToken::Kind kind) {
  using Kind = PhCodeToken::Kind;
  switch (kind) {
  case Kind::Keyword:
    return QStringLiteral("keyword");
  case Kind::String:
    return QStringLiteral("string");
  case Kind::Comment:
    return QStringLiteral("comment");
  case Kind::Number:
    return QStringLiteral("number");
  case Kind::Namespace:
    return QStringLiteral("namespace");
  case Kind::Type:
    return QStringLiteral("type");
  case Kind::Function:
    return QStringLiteral("function");
  case Kind::Variable:
    return QStringLiteral("variable");
  case Kind::Property:
    return QStringLiteral("property");
  case Kind::Constant:
    return QStringLiteral("constant");
  }
  return {};
}

} // namespace

QList<PhCodeHighlighter::Token>
PhCodeHighlighter::tokens(const QString &line, const PhScriptSyntax &syntax,
                          int &state) {
  QList<Token> out;
  // A text of no language: a number in it is no token either.
  if (syntax.keywords.empty() && syntax.lineComment.empty() &&
      syntax.blockCommentStart.empty() && syntax.quotes.empty() &&
      syntax.rawQuotes.empty())
    return out;
  const int size = static_cast<int>(line.size());
  const auto add = [&out](int start, int end, Kind kind) {
    if (end > start)
      out.append({start, end - start, kind});
  };
  // From `from`, through the closing `token`; the line's end when it does not
  // close here, which leaves `state` as it was.
  const auto closeAt = [&](int from, const std::string &token) {
    const qsizetype found = line.indexOf(QString::fromStdString(token), from);
    if (found < 0)
      return size;
    state = Plain;
    return static_cast<int>(found + qsizetype(token.size()));
  };

  int at = 0;
  if (state == InBlockComment) {
    at = closeAt(0, syntax.blockCommentEnd);
    add(0, at, Kind::Comment);
  } else if (state >= InRawQuote &&
             state - InRawQuote < int(syntax.rawQuotes.size())) {
    at = closeAt(0, syntax.rawQuotes[size_t(state - InRawQuote)]);
    add(0, at, Kind::String);
  } else {
    state = Plain;
  }

  // Longest first, so """ is not read as an empty string and a quote.
  std::vector<size_t> raw(syntax.rawQuotes.size());
  for (size_t i = 0; i < raw.size(); ++i)
    raw[i] = i;
  std::ranges::sort(raw, [&](size_t a, size_t b) {
    return syntax.rawQuotes[a].size() > syntax.rawQuotes[b].size();
  });

  while (at < size && state == Plain) {
    if (startsAt(line, at, syntax.lineComment)) {
      add(at, size, Kind::Comment);
      break;
    }
    if (startsAt(line, at, syntax.blockCommentStart)) {
      state = InBlockComment;
      const int end = closeAt(at + int(syntax.blockCommentStart.size()),
                              syntax.blockCommentEnd);
      add(at, end, Kind::Comment);
      at = end;
      continue;
    }
    const auto rawQuote = std::ranges::find_if(
        raw, [&](size_t i) { return startsAt(line, at, syntax.rawQuotes[i]); });
    if (rawQuote != raw.end()) {
      const std::string &quote = syntax.rawQuotes[*rawQuote];
      state = InRawQuote + int(*rawQuote);
      const int end = closeAt(at + int(quote.size()), quote);
      add(at, end, Kind::String);
      at = end;
      continue;
    }
    const auto quote = std::ranges::find_if(
        syntax.quotes, [&](const auto &q) { return startsAt(line, at, q); });
    if (quote != syntax.quotes.end()) {
      const QString close = QString::fromStdString(*quote);
      int end = at + int(close.size());
      while (end < size && !QStringView(line).mid(end).startsWith(close))
        end += line[end] == u'\\' ? 2 : 1;
      end = std::min(size, end + int(close.size()));
      add(at, end, Kind::String);
      at = end;
      continue;
    }
    if (isWordChar(line[at])) {
      int end = at;
      while (end < size && (isWordChar(line[end]) ||
                            (line[at].isDigit() && line[end] == u'.')))
        ++end;
      const QString word = line.mid(at, end - at);
      if (line[at].isDigit())
        add(at, end, Kind::Number);
      else if (std::ranges::find(syntax.keywords, word.toStdString()) !=
               syntax.keywords.end())
        add(at, end, Kind::Keyword);
      at = end;
      continue;
    }
    ++at;
  }
  return out;
}

QList<PhCodeHighlighter::Token>
PhCodeHighlighter::shifted(const QList<Token> &tokens, const QString &before,
                           const QString &line) {
  if (before == line)
    return tokens;
  // The edit is what is between the start and the end the two have in common.
  const int shorter = static_cast<int>(std::min(before.size(), line.size()));
  int head = 0;
  while (head < shorter && before[head] == line[head])
    ++head;
  int tail = 0;
  while (tail < shorter - head &&
         before[before.size() - 1 - tail] == line[line.size() - 1 - tail])
    ++tail;
  const int editEnd = static_cast<int>(before.size()) - tail;
  const int moved = static_cast<int>(line.size() - before.size());

  QList<Token> out;
  for (Token token : tokens) {
    const int end = token.start + token.length;
    if (token.start >= editEnd) {
      token.start += moved;
    } else if (token.start >= head) {
      continue;
    } else if (end >= head) {
      int wordEnd = token.start;
      while (wordEnd < line.size() && isWordChar(line[wordEnd]))
        ++wordEnd;
      token.length = wordEnd - token.start;
    }
    if (token.length > 0)
      out.append(token);
  }
  return out;
}

PhCodeHighlighter::PhCodeHighlighter(QObject *parent)
    : QSyntaxHighlighter(parent) {}

void PhCodeHighlighter::setTextDocument(QQuickTextDocument *document) {
  if (_textDocument == document)
    return;
  _textDocument = document;
  setDocument(document ? document->textDocument() : nullptr);
  emit changed();
}

void PhCodeHighlighter::setLanguage(const QString &language) {
  if (_language == language)
    return;
  _language = language;
  _syntax = {};
  if (auto *scripting = PhEditor::engine().findSubsystem<PhScriptingServer>())
    for (const PhScriptLanguageInfo &info :
         scripting->registeredLanguageInfos())
      if (QString::fromStdString(info.name) == language)
        _syntax = info.syntax;
  rehighlight();
  emit changed();
}

void PhCodeHighlighter::setSemanticTokens(const PhCodeTokens &tokens) {
  _semanticTokens = tokens;
  if (QTextDocument *text = document()) {
    // Most answers change a line or two: only those are laid out again. All of
    // them are found first, since what a line shows may be of one above it.
    QList<QTextBlock> changed;
    for (QTextBlock block = text->begin(); block.isValid();
         block = block.next())
      if (semanticTokensOf(block) != tokens.lines.value(block.blockNumber()))
        changed.append(block);
    // A line with no tokens has data too: it is not one that was put there
    // since.
    for (QTextBlock block = text->begin(); block.isValid();
         block = block.next())
      block.setUserData(
          tokens.lines.isEmpty()
              ? nullptr
              : new SemanticLine(block.text(),
                                 tokens.lines.value(block.blockNumber())));
    for (const QTextBlock &block : changed)
      rehighlightBlock(block);
  }
  emit changed();
}

void PhCodeHighlighter::setColors(const QVariantMap &colors) {
  if (_colors == colors)
    return;
  _colors = colors;
  rehighlight();
  emit changed();
}

void PhCodeHighlighter::highlightBlock(const QString &text) {
  int state = previousBlockState();
  const QList<Token> read = tokens(text, _syntax, state);
  setCurrentBlockState(state);

  const auto paint = [this](const Token &token) {
    const QColor color = _colors.value(colorName(token.kind)).value<QColor>();
    if (!color.isValid())
      return;
    QTextCharFormat format;
    format.setForeground(color);
    setFormat(token.start, token.length, format);
  };
  for (const Token &token : read)
    paint(token);
  // Over a string, for what is written into it, but not over a comment: code
  // in it is still a comment.
  if (_semanticTokens.lines.isEmpty())
    return;
  const QList<Token> names = semanticTokensOf(currentBlock());
  // Those of the line above are its own from here: it may be broken again.
  if (!currentBlockUserData() && !names.isEmpty())
    setCurrentBlockUserData(new SemanticLine(text, names));
  for (const Token &token : names)
    if (std::ranges::none_of(read, [&](const Token &other) {
          return other.kind == Kind::Comment &&
                 token.start < other.start + other.length &&
                 other.start < token.start + token.length;
        }))
      paint(token);
}

static void registerQmlTypes_PhCodeHighlighter() {
  qmlRegisterType<PhCodeHighlighter>("Phantom", 1, 0, "PhCodeHighlighter");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhCodeHighlighter)
