#pragma once

#include "common/PhEditorApi.hpp"
#include "script/PhCodeTokens.hpp"
#include <scripting/PhScriptTypes.hpp>

#include <QList>
#include <QQuickTextDocument>
#include <QString>
#include <QSyntaxHighlighter>
#include <QVariantMap>

// Colours a script in a TextArea:
// PhCodeHighlighter { textDocument: area.textDocument; language: "go" }.
//
// Its language's PhScriptSyntax colours what can be read off a line, as it is
// typed. What a name is only a language server knows (`semanticTokens`): its
// answers go over that, and follow the text until the next one.
class PH_EDITOR_API PhCodeHighlighter : public QSyntaxHighlighter {
  Q_OBJECT
  Q_PROPERTY(QQuickTextDocument *textDocument READ textDocument WRITE
                 setTextDocument NOTIFY changed)
  // The language's name, as the scripting server registered it.
  Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY changed)
  // Of the text as it is now.
  Q_PROPERTY(PhCodeTokens semanticTokens READ semanticTokens WRITE
                 setSemanticTokens NOTIFY changed)
  // The theme's `color.code`: a colour for each PhCodeToken::Kind, by its name
  // in lower case. What has none is left in the colour of the text.
  Q_PROPERTY(QVariantMap colors READ colors WRITE setColors NOTIFY changed)

public:
  using Token = PhCodeToken;
  using Kind = PhCodeToken::Kind;
  // What a line ends inside, for the next one to start in.
  enum : int { Plain = -1, InBlockComment = 0, InRawQuote = 1 };

  // The tokens of one line. `state` is what the previous line ended inside
  // (Plain, InBlockComment, InRawQuote + the quote's index), and becomes what
  // this one does.
  static QList<Token> tokens(const QString &line, const PhScriptSyntax &syntax,
                             int &state);

  // Where the tokens found in `before` are in `line`, which it was edited to.
  // One the edit is in or against covers the word it has become; one that was
  // typed over is gone.
  static QList<Token> shifted(const QList<Token> &tokens, const QString &before,
                              const QString &line);

  explicit PhCodeHighlighter(QObject *parent = nullptr);

  QQuickTextDocument *textDocument() const { return _textDocument; }
  void setTextDocument(QQuickTextDocument *document);
  const QString &language() const { return _language; }
  void setLanguage(const QString &language);
  const PhCodeTokens &semanticTokens() const { return _semanticTokens; }
  void setSemanticTokens(const PhCodeTokens &tokens);
  const QVariantMap &colors() const { return _colors; }
  void setColors(const QVariantMap &colors);

signals:
  void changed();

protected:
  void highlightBlock(const QString &text) override;

private:
  QQuickTextDocument *_textDocument = nullptr;
  QString _language;
  PhScriptSyntax _syntax;
  PhCodeTokens _semanticTokens;
  QVariantMap _colors;
};
