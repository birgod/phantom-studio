#pragma once

#include <scripting/PhScriptTypes.hpp>

#include <QColor>
#include <QList>
#include <QQuickTextDocument>
#include <QString>
#include <QSyntaxHighlighter>

// Colours a script in a TextArea by its language's PhScriptSyntax:
// PhCodeHighlighter { textDocument: area.textDocument; language: "go" }.
class PhCodeHighlighter : public QSyntaxHighlighter {
  Q_OBJECT
  Q_PROPERTY(QQuickTextDocument *textDocument READ textDocument WRITE
                 setTextDocument NOTIFY changed)
  // The language's name, as the scripting server registered it.
  Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY changed)
  Q_PROPERTY(QColor keywordColor READ keywordColor WRITE setKeywordColor NOTIFY
                 changed)
  Q_PROPERTY(
      QColor stringColor READ stringColor WRITE setStringColor NOTIFY changed)
  Q_PROPERTY(QColor commentColor READ commentColor WRITE setCommentColor NOTIFY
                 changed)
  Q_PROPERTY(
      QColor numberColor READ numberColor WRITE setNumberColor NOTIFY changed)

public:
  enum class Kind { Keyword, String, Comment, Number };
  struct Token {
    int start = 0;
    int length = 0;
    Kind kind = Kind::Keyword;
  };
  // What a line ends inside, for the next one to start in.
  enum : int { Plain = -1, InBlockComment = 0, InRawQuote = 1 };

  // The tokens of one line. `state` is what the previous line ended inside
  // (Plain, InBlockComment, InRawQuote + the quote's index), and becomes what
  // this one does.
  static QList<Token> tokens(const QString &line, const PhScriptSyntax &syntax,
                             int &state);

  explicit PhCodeHighlighter(QObject *parent = nullptr);

  QQuickTextDocument *textDocument() const { return _textDocument; }
  void setTextDocument(QQuickTextDocument *document);
  const QString &language() const { return _language; }
  void setLanguage(const QString &language);
  QColor keywordColor() const { return _keywordColor; }
  void setKeywordColor(const QColor &color);
  QColor stringColor() const { return _stringColor; }
  void setStringColor(const QColor &color);
  QColor commentColor() const { return _commentColor; }
  void setCommentColor(const QColor &color);
  QColor numberColor() const { return _numberColor; }
  void setNumberColor(const QColor &color);

signals:
  void changed();

protected:
  void highlightBlock(const QString &text) override;

private:
  void setColor(QColor &member, const QColor &color);

  QQuickTextDocument *_textDocument = nullptr;
  QString _language;
  PhScriptSyntax _syntax;
  QColor _keywordColor;
  QColor _stringColor;
  QColor _commentColor;
  QColor _numberColor;
};
