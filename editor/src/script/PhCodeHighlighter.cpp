#include "script/PhCodeHighlighter.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QCoreApplication>
#include <QQmlEngine>
#include <QTextCharFormat>
#include <algorithm>

namespace {

bool startsAt(const QString &line, int at, const std::string &token) {
  return !token.empty() &&
         QStringView(line).mid(at).startsWith(QString::fromStdString(token));
}

bool isWordChar(QChar c) { return c.isLetterOrNumber() || c == u'_'; }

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

void PhCodeHighlighter::setColor(QColor &member, const QColor &color) {
  if (member == color)
    return;
  member = color;
  rehighlight();
  emit changed();
}

void PhCodeHighlighter::setKeywordColor(const QColor &color) {
  setColor(_keywordColor, color);
}

void PhCodeHighlighter::setStringColor(const QColor &color) {
  setColor(_stringColor, color);
}

void PhCodeHighlighter::setCommentColor(const QColor &color) {
  setColor(_commentColor, color);
}

void PhCodeHighlighter::setNumberColor(const QColor &color) {
  setColor(_numberColor, color);
}

void PhCodeHighlighter::highlightBlock(const QString &text) {
  int state = previousBlockState();
  for (const Token &token : tokens(text, _syntax, state)) {
    QTextCharFormat format;
    switch (token.kind) {
    case Kind::Keyword:
      format.setForeground(_keywordColor);
      break;
    case Kind::String:
      format.setForeground(_stringColor);
      break;
    case Kind::Comment:
      format.setForeground(_commentColor);
      break;
    case Kind::Number:
      format.setForeground(_numberColor);
      break;
    }
    setFormat(token.start, token.length, format);
  }
  setCurrentBlockState(state);
}

static void registerQmlTypes_PhCodeHighlighter() {
  qmlRegisterType<PhCodeHighlighter>("Phantom", 1, 0, "PhCodeHighlighter");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhCodeHighlighter)
