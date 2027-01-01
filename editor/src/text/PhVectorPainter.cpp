#include "text/PhVectorPainter.hpp"

#include <core/PhVectorDocument.hpp>

#include <QBrush>
#include <QGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTransform>

namespace {

using Paint = PhVectorDocument::Paint;

QColor colorOf(const PhColor &color) {
  const auto within = [](float part) { return std::clamp(part, 0.0f, 1.0f); };
  return QColor::fromRgbF(within(color.r), within(color.g), within(color.b),
                          within(color.a));
}
QPointF pointOf(const PhVector2f &at) { return {at.x(), at.y()}; }
QTransform transformOf(const PhVectorTransform &m) {
  return {m[0], m[1], m[2], m[3], m[4], m[5]};
}

QBrush brushOf(const Paint &paint) {
  if (paint.kind == Paint::Kind::Solid)
    return colorOf(paint.color);
  const auto back = PhVectorTransforms::inverted(paint.toGradient);
  if (!back)
    return colorOf(paint.colorAlong(0.5f));
  const double offset = paint.offsetWithin();
  QTransform places = transformOf(*back);
  QGradient gradient;
  if (paint.kind == Paint::Kind::Linear) {
    gradient = QLinearGradient(offset, 0.0, offset + 1.0, 0.0);
  } else if (paint.kind == Paint::Kind::Radial) {
    gradient = QRadialGradient({0.0, 0.0}, 1.0, pointOf(paint.focalWithin()),
                               paint.focalRadiusWithin());
  } else {
    // Qt goes round from X towards where Y is less.
    gradient = QConicalGradient({0.0, 0.0}, 360.0 * offset);
    places = QTransform::fromScale(1.0, -1.0) * places;
  }
  for (const Paint::Stop &stop : paint.stops)
    gradient.setColorAt(std::clamp(stop.at, 0.0f, 1.0f), colorOf(stop.color));
  gradient.setSpread(
      paint.spread == Paint::Spread::Reflect  ? QGradient::ReflectSpread
      : paint.spread == Paint::Spread::Repeat ? QGradient::RepeatSpread
                                              : QGradient::PadSpread);
  QBrush brush(gradient);
  brush.setTransform(places);
  return brush;
}

QPainterPath pathOf(const PhVectorDocument::Node &node) {
  using Step = PhVectorPath::Step;
  QPainterPath path;
  path.setFillRule(node.rule == PhOutlines::Rule::NonZero ? Qt::WindingFill
                                                          : Qt::OddEvenFill);
  size_t at = 0;
  const auto next = [&] { return pointOf(node.path.points[at++]); };
  for (const Step step : node.path.steps) {
    if (at + (step == Step::Cubic   ? 3
              : step == Step::Close ? 0
                                    : 1) >
        node.path.points.size())
      break;
    if (step == Step::Move) {
      path.moveTo(next());
    } else if (step == Step::Line) {
      path.lineTo(next());
    } else if (step == Step::Cubic) {
      const QPointF a = next(), b = next();
      path.cubicTo(a, b, next());
    } else {
      path.closeSubpath();
    }
  }
  return path;
}

void paint(QPainter &painter, const PhVectorDocument::Node &node) {
  using Join = PhOutlines::Pen::Join;
  using Cap = PhOutlines::Pen::Cap;
  painter.save();
  painter.setTransform(transformOf(node.transform), true);
  painter.setOpacity(painter.opacity() * node.opacity);
  for (const PhVectorDocument::Node &child : node.children)
    paint(painter, child);
  if (!node.path.steps.empty()) {
    const QPainterPath path = pathOf(node);
    if (node.fill)
      painter.fillPath(path, brushOf(*node.fill));
    if (node.stroke && node.pen.width > 0.0f) {
      QPen pen(brushOf(*node.stroke), node.pen.width);
      pen.setJoinStyle(node.pen.join == Join::Round   ? Qt::RoundJoin
                       : node.pen.join == Join::Bevel ? Qt::BevelJoin
                                                      : Qt::SvgMiterJoin);
      pen.setCapStyle(node.pen.cap == Cap::Round    ? Qt::RoundCap
                      : node.pen.cap == Cap::Square ? Qt::SquareCap
                                                    : Qt::FlatCap);
      painter.strokePath(path, pen);
    }
  }
  painter.restore();
}

} // namespace

void phPaint(QPainter &painter, const PhVectorDocument &document) {
  paint(painter, document.root);
}