#pragma once

#include "common/PhEditorApi.hpp"

#include <QObject>
#include <QVariantList>

// What the filters of an equaliser (PhAudioFilterCurve) do to a sound, for a
// field that draws it: worked out by the engine, as the sound is.
class PH_EDITOR_API PhFilterResponse : public QObject {
  Q_OBJECT

public:
  explicit PhFilterResponse(QObject *parent = nullptr) : QObject(parent) {}

  // In decibels, at `count` frequencies from the one to the other, as far from
  // each other in octaves. Of those that are on.
  Q_INVOKABLE QVariantList decibels(const QVariantList &bands, double from,
                                    double to, int count) const;
};
