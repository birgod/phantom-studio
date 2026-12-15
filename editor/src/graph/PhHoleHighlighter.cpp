#include "graph/PhHoleHighlighter.hpp"

#include <scene/graph/PhTextTemplate.hpp>

#include <QCoreApplication>
#include <QQmlEngine>
#include <QTextCharFormat>

PhHoleHighlighter::PhHoleHighlighter(QObject *parent)
    : QSyntaxHighlighter(parent) {}

void PhHoleHighlighter::setTextDocument(QQuickTextDocument *document) {
  if (_textDocument == document)
    return;
  _textDocument = document;
  setDocument(document ? document->textDocument() : nullptr);
  emit changed();
}

void PhHoleHighlighter::setMissing(const QStringList &missing) {
  if (_missing == missing)
    return;
  _missing = missing;
  rehighlight();
  emit changed();
}

void PhHoleHighlighter::setColor(const QColor &color) {
  if (_color == color)
    return;
  _color = color;
  rehighlight();
  emit changed();
}

void PhHoleHighlighter::setMissingColor(const QColor &color) {
  if (_missingColor == color)
    return;
  _missingColor = color;
  rehighlight();
  emit changed();
}

void PhHoleHighlighter::highlightBlock(const QString &text) {
  const std::string line = text.toStdString();
  // The holes are counted in bytes, the document in UTF-16.
  const auto at = [&line](size_t byte) {
    return static_cast<int>(
        QString::fromUtf8(line.data(), static_cast<qsizetype>(byte)).size());
  };
  for (const auto &hole : PhTextTemplate::holes(line)) {
    QTextCharFormat format;
    format.setForeground(
        _missing.contains(QString::fromStdString(hole.name + hole.path))
            ? _missingColor
            : _color);
    const int begin = at(hole.begin);
    setFormat(begin, at(hole.end) - begin, format);
  }
}

static void registerQmlTypes_PhHoleHighlighter() {
  qmlRegisterType<PhHoleHighlighter>("Phantom", 1, 0, "PhHoleHighlighter");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhHoleHighlighter)
