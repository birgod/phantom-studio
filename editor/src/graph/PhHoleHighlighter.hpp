#pragma once

#include <QColor>
#include <QQuickTextDocument>
#include <QStringList>
#include <QSyntaxHighlighter>

// Colours the holes of a text (PhTextTemplate) in a TextArea: PhHoleHighlighter
// { textDocument: area.textDocument }.
class PhHoleHighlighter : public QSyntaxHighlighter {
  Q_OBJECT
  Q_PROPERTY(QQuickTextDocument *textDocument READ textDocument WRITE
                 setTextDocument NOTIFY changed)
  // Holes as they are written ("order.name") that have nothing to show.
  Q_PROPERTY(QStringList missing READ missing WRITE setMissing NOTIFY changed)
  Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY changed)
  Q_PROPERTY(QColor missingColor READ missingColor WRITE setMissingColor NOTIFY
                 changed)

public:
  explicit PhHoleHighlighter(QObject *parent = nullptr);

  QQuickTextDocument *textDocument() const { return _textDocument; }
  void setTextDocument(QQuickTextDocument *document);
  const QStringList &missing() const { return _missing; }
  void setMissing(const QStringList &missing);
  QColor color() const { return _color; }
  void setColor(const QColor &color);
  QColor missingColor() const { return _missingColor; }
  void setMissingColor(const QColor &color);

signals:
  void changed();

protected:
  void highlightBlock(const QString &text) override;

private:
  QQuickTextDocument *_textDocument = nullptr;
  QStringList _missing;
  QColor _color;
  QColor _missingColor;
};
