#pragma once

#include "common/PhEditorApi.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

// Where a text is parted into phrases, for a field that shows it and has it
// corrected by hand. What is corrected is in the text itself, as characters
// that are not to be seen (phPhraseStarts): a zero width space parts it, and a
// word joiner keeps it together.
class PH_EDITOR_API PhPhraseEdits : public QObject {
  Q_OBJECT

public:
  explicit PhPhraseEdits(QObject *parent = nullptr) : QObject(parent) {}

  // The phrases of each line, up to `most` letters in all. A phrase is
  // {gap, letters}: what parts it from the one before ("" for the first of a
  // line, "space", "told" by the engine or "cut" by hand). A letter is
  // {text, at, isJoined}, `at` being what `toggled` takes.
  Q_INVOKABLE QVariantList lines(const QString &text, int most) const;
  // Parted before the letter `at` where it was not, and together where it was;
  // the character for it is only there if the engine tells otherwise.
  Q_INVOKABLE QString toggled(const QString &text, int at) const;

  Q_INVOKABLE bool isCorrected(const QString &text) const;
  // Without what was corrected.
  Q_INVOKABLE QString plain(const QString &text) const;
  // `text` once its plain form has been rewritten to `typed`: what was
  // corrected stays where nothing was typed.
  Q_INVOKABLE QString retyped(const QString &text, const QString &typed) const;
};
