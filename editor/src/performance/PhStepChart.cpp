#include "performance/PhStepChart.hpp"

#include "performance/PhPerformanceModel.hpp"

#include <QCoreApplication>
#include <QPainter>
#include <QPolygonF>
#include <QtQml>
#include <algorithm>
#include <array>
#include <cmath>

PhStepChart::PhStepChart(QQuickItem *parent) : QQuickPaintedItem(parent) {
  connect(this, &PhStepChart::styleChanged, this, [this] { update(); });
}

PhPerformanceModel *PhStepChart::model() const { return _model; }

void PhStepChart::setModel(PhPerformanceModel *model) {
  if (_model == model)
    return;
  if (_model)
    disconnect(_model, nullptr, this, nullptr);
  _model = model;
  if (_model)
    connect(_model, &PhPerformanceModel::changed, this, &PhStepChart::rescale);
  rescale();
  emit modelChanged();
}

void PhStepChart::geometryChange(const QRectF &now, const QRectF &before) {
  QQuickPaintedItem::geometryChange(now, before);
  rescale();
}

size_t PhStepChart::firstDrawn() const {
  const size_t count = _model ? _model->steps().size() : 0;
  const auto room = static_cast<size_t>(std::max(0.0, width() / kPitch));
  return count - std::min(count, room);
}

// Room for a frame and a half, more where the bars ask for it, and no more
// than six frames: one long stall would leave the rest nothing to be seen by.
void PhStepChart::rescale() {
  double longest = 0.0;
  double frame = 0.0;
  if (_model) {
    const auto &steps = _model->steps();
    for (size_t i = firstDrawn(); i < steps.size(); ++i)
      longest =
          std::max<double>(longest, std::max(steps[i].stepMs, steps[i].gpuMs));
    if (!steps.empty())
      frame = steps.back().frameMs;
  }
  double top = std::max(longest * 1.1, frame * 1.5);
  if (frame > 0.0) {
    // In halves of a frame, or it would never stand still.
    top = std::ceil(top / (frame * 0.5)) * frame * 0.5;
    top = std::min(top, frame * 6.0);
  }
  _topMs = std::max(top, 0.1);
  _frameMs = frame;
  emit scaleChanged();
  update();
}

double PhStepChart::frameY() const {
  return _frameMs > 0.0 ? height() * (1.0 - _frameMs / _topMs) : -1.0;
}

qulonglong PhStepChart::stepAt(double x) const {
  if (!_model || x < 0.0 || x >= width())
    return 0;
  const auto &steps = _model->steps();
  const auto back = static_cast<size_t>((width() - x) / kPitch);
  return back < steps.size() - firstDrawn()
             ? steps[steps.size() - 1 - back].number
             : 0;
}

double PhStepChart::xOf(qulonglong number) const {
  if (!_model || _model->steps().empty() || !_model->findStep(number))
    return -1.0;
  const auto back =
      static_cast<double>(_model->steps().back().number - number + 1);
  return width() - back * kPitch;
}

void PhStepChart::paint(QPainter *painter) {
  if (!_model)
    return;
  const auto &steps = _model->steps();
  const double scale = height() / _topMs;
  std::array<QColor, PhPerformanceModel::kColors> colors;
  for (size_t i = 0; i < colors.size(); ++i)
    colors[i] = static_cast<qsizetype>(i) < _partColors.size()
                    ? _partColors[static_cast<qsizetype>(i)].value<QColor>()
                    : QColor(Qt::gray);

  QPolygonF gpu;
  for (size_t i = firstDrawn(); i < steps.size(); ++i) {
    const double x = width() - static_cast<double>(steps.size() - i) * kPitch;
    const auto ms = PhPerformanceModel::colored(steps[i]);
    double y = height();
    for (size_t part = 0; part < ms.size() && y > 0.0; ++part) {
      const double tall = std::min(ms[part] * scale, y);
      painter->fillRect(QRectF(x, y - tall, kPitch - 1, tall), colors[part]);
      y -= tall;
    }
    gpu.append({x + (kPitch - 1) / 2.0,
                height() - std::min(steps[i].gpuMs * scale, height() - 1)});
  }

  if (_frameMs > 0.0) {
    painter->setPen(QPen(_lineColor, 1, Qt::DashLine));
    painter->drawLine(QPointF(0, frameY()), QPointF(width(), frameY()));
  }
  painter->setRenderHint(QPainter::Antialiasing);
  painter->setPen(QPen(_gpuColor, 1.5));
  painter->drawPolyline(gpu);
  painter->setRenderHint(QPainter::Antialiasing, false);

  if (const double x = xOf(_model->pickedStep()); x >= 0.0) {
    painter->setPen(QPen(_pickColor, 1));
    painter->drawRect(QRectF(x - 1, 0.5, kPitch, height() - 1));
  }
}

static void registerQmlTypes_PhStepChart() {
  qmlRegisterType<PhStepChart>("Phantom", 1, 0, "PhStepChart");
  qmlRegisterUncreatableType<PhPerformanceModel>(
      "Phantom", 1, 0, "PhPerformanceModel", "The window has one");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhStepChart)
