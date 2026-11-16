#pragma once

#include "log/PhLogPanelModel.hpp"

#include <QMetaObject>
#include <QPointer>
#include <QString>
#include <chrono>
#include <ctime>
#include <mutex>

#include <spdlog/sinks/base_sink.h>

class PhQtLogSink : public spdlog::sinks::base_sink<std::mutex> {
public:
  explicit PhQtLogSink(PhLogPanelModel *model) : _model(model) {}

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    if (!_model)
      return;

    const std::time_t t = std::chrono::system_clock::to_time_t(msg.time);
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
        msg.payload.data(), static_cast<int>(msg.payload.size()));
    const int level = static_cast<int>(msg.level);
    // Borrowed from the caller, so copied before the call returns.
    const QString file =
        msg.source.empty() ? QString() : QString::fromUtf8(msg.source.filename);

    QMetaObject::invokeMethod(_model, "appendEntry", Qt::QueuedConnection,
                              Q_ARG(int, level), Q_ARG(QString, time),
                              Q_ARG(QString, text), Q_ARG(QString, file),
                              Q_ARG(int, msg.source.line));
  }

  void flush_() override {}

private:
  QPointer<PhLogPanelModel> _model;
};
