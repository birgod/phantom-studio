#pragma once

#include "common/PhEditorApi.hpp"

#include <QColor>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QVariantList>

class PhPerformanceModel;

// The steps of a PhPerformanceModel as bars, the newest on the right: what each
// was spent on stacked up, against the time a frame has, and what the GPU
// worked for it as a line over them.
class PH_EDITOR_API PhStepChart : public QQuickPaintedItem {
  Q_OBJECT
  Q_PROPERTY(
      PhPerformanceModel *model READ model WRITE setModel NOTIFY modelChanged)
  // theme.color.performance.parts.
  Q_PROPERTY(QVariantList partColors MEMBER _partColors NOTIFY styleChanged)
  Q_PROPERTY(QColor lineColor MEMBER _lineColor NOTIFY styleChanged)
  Q_PROPERTY(QColor gpuColor MEMBER _gpuColor NOTIFY styleChanged)
  Q_PROPERTY(QColor pickColor MEMBER _pickColor NOTIFY styleChanged)
  // What the top is, and where the line of a frame's time is, in items'
  // coordinates (less than 0: there is none).
  Q_PROPERTY(double topMs READ topMs NOTIFY scaleChanged)
  Q_PROPERTY(double frameY READ frameY NOTIFY scaleChanged)
  Q_PROPERTY(double frameMs READ frameMs NOTIFY scaleChanged)

public:
  explicit PhStepChart(QQuickItem *parent = nullptr);

  PhPerformanceModel *model() const;
  void setModel(PhPerformanceModel *model);
  double topMs() const { return _topMs; }
  double frameMs() const { return _frameMs; }
  double frameY() const;

  void paint(QPainter *painter) override;

  // The step drawn at `x`; 0 for none.
  Q_INVOKABLE qulonglong stepAt(double x) const;
  // The left edge of its bar; less than 0 when it is not drawn.
  Q_INVOKABLE double xOf(qulonglong number) const;

  static constexpr int kPitch = 4; // a bar and the gap after it

signals:
  void modelChanged();
  void styleChanged();
  void scaleChanged();

protected:
  void geometryChange(const QRectF &now, const QRectF &before) override;

private:
  size_t firstDrawn() const;
  void rescale();

  QPointer<PhPerformanceModel> _model;
  QVariantList _partColors;
  QColor _lineColor;
  QColor _gpuColor;
  QColor _pickColor;
  double _topMs = 1.0;
  double _frameMs = 0.0;
};
