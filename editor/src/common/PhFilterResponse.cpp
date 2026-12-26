#include "common/PhFilterResponse.hpp"

#include <audio/dsp/PhAudioFilter.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtQml>
#include <algorithm>
#include <cmath>

QVariantList PhFilterResponse::decibels(const QVariantList &bands, double from,
                                        double to, int count) const {
  // As fast as sound is usually played. It tells only at the very top.
  constexpr double kSampleRate = 48000.0;
  PhAudioFilterCurve curve;
  // A list is read by the types its elements say they are.
  QJsonArray typed;
  for (const QVariant &band : bands) {
    QJsonObject fields = QJsonObject::fromVariantMap(band.toMap());
    fields["__type"] = "FilterBand";
    typed.append(fields);
  }
  const QByteArray json = QJsonDocument(QJsonObject{{"bands", typed}})
                              .toJson(QJsonDocument::Compact);
  PhReflectionArchive::load(&curve,
                            PhTypeRegistry::getType<PhAudioFilterCurve>(),
                            PhArchive::fromJson(json.toStdString()));
  QVariantList levels;
  levels.reserve(std::max(0, count));
  for (int i = 0; i < count; ++i)
    levels.append(curve.decibels(
        from * std::pow(to / from, count > 1 ? i / (count - 1.0) : 0.0),
        kSampleRate));
  return levels;
}

static void registerQmlTypes_PhFilterResponse() {
  qmlRegisterType<PhFilterResponse>("Phantom", 1, 0, "PhFilterResponse");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhFilterResponse)
