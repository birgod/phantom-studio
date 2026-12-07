#pragma once

#include "log/PhLogPanelModel.hpp"
#include <core/PhLog.hpp>

#include <QMetaObject>
#include <QPointer>
#include <QString>
#include <chrono>
#include <ctime>

class PhQtLogSink : public PhLog::Sink {
public:
  explicit PhQtLogSink(PhLogPanelModel *model) : _model(model) {}

  void write(const PhLog::Record &record) override {
    if (!_model)
      return;

    const std::time_t t = std::chrono::system_clock::to_time_t(record.time);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char timeBuf[9];
    std::strftime(timeBuf, sizeof(timeBuf), "%H:%M:%S", &tm);

    const QString time = QString::fromLatin1(timeBuf);
    const QString text = QString::fromUtf8(
        record.message.data(), static_cast<int>(record.message.size()));
    const int level = static_cast<int>(record.level);
    // Borrowed from the caller, so copied before the call returns.
    const QString file = QString::fromUtf8(
        record.file.data(), static_cast<int>(record.file.size()));

    QMetaObject::invokeMethod(_model, "appendEntry", Qt::QueuedConnection,
                              Q_ARG(int, level), Q_ARG(QString, time),
                              Q_ARG(QString, text), Q_ARG(QString, file),
                              Q_ARG(int, record.line));
  }

private:
  QPointer<PhLogPanelModel> _model;
};
