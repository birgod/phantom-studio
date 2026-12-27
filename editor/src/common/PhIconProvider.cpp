#include "common/PhIconProvider.hpp"

#include <core/PhLog.hpp>

#include <QColor>
#include <QFile>
#include <QMutex>
#include <QPainter>
#include <QPixmap>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSet>
#include <QSvgRenderer>
#include <QUrlQuery>
#include <optional>

namespace {
// All in the units of Tabler's drawings, 24 to a side.
constexpr qreal kSide = 24.0;
constexpr qreal kStroke = 2.0;
// Smaller, a badge closes up at 16px; larger, it hides what it is put on.
constexpr qreal kBadgeScale = 0.5;
constexpr qreal kBadgeCenter = 4.5; // from the two edges of its corner
constexpr qreal kBadgeRoom = 5.7;   // the radius cleared around it
// Without giving way, a small icon (keyframe) loses its shape to the badge.
constexpr qreal kBadgedScale = 0.8;
constexpr const char *kStrike = "<path d=\"M3 3l18 18\"/>";

struct IconParts {
  QByteArray base;
  bool filled = false;
  QByteArray badge;
  bool struck = false;
  bool left = false;
  bool top = false;
};

// What is drawn in a bundled icon, without the <svg> around it.
QByteArray drawing(const QString &name) {
  QFile file(QStringLiteral(":/icons/%1.svg").arg(name));
  if (!file.open(QIODevice::ReadOnly))
    return {};
  const QByteArray svg = file.readAll();
  const qsizetype begin = svg.indexOf('>', svg.indexOf("<svg")) + 1;
  return svg.mid(begin, svg.lastIndexOf("</svg>") - begin);
}

std::optional<IconParts> partsOf(const QString &name) {
  static const QRegularExpression form(QStringLiteral(
      "^([a-z0-9-]+)(\\.filled)?(?:\\+([a-z0-9-]+)(?:@([tb])([lr]))?)?$"));
  const QRegularExpressionMatch match = form.match(name);
  if (!match.hasMatch())
    return std::nullopt;
  IconParts parts;
  parts.base = drawing(match.captured(1));
  parts.filled = match.hasCaptured(2);
  parts.top = match.captured(4) == QLatin1String("t");
  parts.left = match.captured(5) == QLatin1String("l");
  const QString badge = match.captured(3);
  parts.struck = badge == QLatin1String("off");
  if (!badge.isEmpty() && !parts.struck)
    parts.badge = drawing(badge);
  if (parts.base.isEmpty() ||
      (!badge.isEmpty() && !parts.struck && parts.badge.isEmpty()))
    return std::nullopt;
  return parts;
}

// Draws at `scale` around `center`, in lines as wide as unscaled ones.
void draw(QPainter &painter, const QByteArray &drawing, bool filled = false,
          qreal scale = 1.0, QPointF center = {kSide / 2, kSide / 2},
          qreal stroke = kStroke) {
  const QString svg =
      QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" "
                     "viewBox=\"0 0 24 24\"><g transform=\"translate(%1 %2) "
                     "scale(%3) translate(-12 -12)\" fill=\"%4\" "
                     "stroke=\"#000\" stroke-width=\"%5\" "
                     "stroke-linecap=\"round\" stroke-linejoin=\"round\">%6"
                     "</g></svg>")
          .arg(center.x())
          .arg(center.y())
          .arg(scale)
          .arg(filled ? QStringLiteral("#000") : QStringLiteral("none"))
          .arg(stroke / scale)
          .arg(QString::fromUtf8(drawing));
  QSvgRenderer(svg.toUtf8()).render(&painter);
}

void drawIcon(QPainter &painter, const IconParts &parts) {
  if (parts.badge.isEmpty()) {
    draw(painter, parts.base, parts.filled);
    if (parts.struck) {
      painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
      draw(painter, kStrike, false, 1.0, {kSide / 2, kSide / 2}, 3 * kStroke);
      painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
      draw(painter, kStrike);
    }
    return;
  }
  const auto across = [](bool low, qreal fromEdge) {
    return low ? fromEdge : kSide - fromEdge;
  };
  const QPointF badge(across(parts.left, kBadgeCenter),
                      across(parts.top, kBadgeCenter));
  // Into the corner across from the badge.
  const qreal half = kSide * kBadgedScale / 2;
  draw(painter, parts.base, parts.filled, kBadgedScale,
       {across(!parts.left, half), across(!parts.top, half)});

  painter.save();
  painter.scale(painter.device()->width() / kSide,
                painter.device()->height() / kSide);
  painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
  painter.setPen(Qt::NoPen);
  painter.setBrush(Qt::black);
  painter.drawEllipse(badge, kBadgeRoom, kBadgeRoom);
  painter.restore();
  draw(painter, parts.badge, false, kBadgeScale, badge);
}

// An icon that is not there is an empty space nobody can explain.
void warnOnce(const QString &name) {
  static QMutex mutex;
  static QSet<QString> warned;
  const QMutexLocker lock(&mutex);
  if (warned.contains(name))
    return;
  warned.insert(name);
  PH_LOG_WARN("No icon '{}': add it with tools/icon/add.py",
              name.toStdString());
}

// Over what is in `image`, with `color` in place of black.
void paintIcon(QImage &image, const QString &name, const QColor &color) {
  if (name.isEmpty())
    return;
  const std::optional<IconParts> parts = partsOf(name);
  if (!parts) {
    warnOnce(name);
    return;
  }
  QImage icon(image.size(), QImage::Format_ARGB32_Premultiplied);
  icon.fill(Qt::transparent);
  {
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    drawIcon(painter, *parts);
    if (color.isValid()) {
      painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
      painter.fillRect(icon.rect(), color);
    }
  }
  QPainter(&image).drawImage(0, 0, icon);
}
} // namespace

PhIconProvider::PhIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image) {}

QImage PhIconProvider::requestImage(const QString &id, QSize *size,
                                    const QSize &requestedSize) {
  QString name = id;
  QColor color;
  // A rounded rectangle filling the image, with no icon named: see
  // PhRoundedFill.qml. `radius` is in the units `width` gives the image's
  // width in -- the item's, where the image itself is in device pixels.
  QColor fill;
  qreal radius = 0;
  qreal width = 0;
  if (const int q = id.indexOf('?'); q >= 0) {
    name = id.left(q);
    const QUrlQuery query(id.mid(q + 1));
    const QString c = query.queryItemValue("color", QUrl::FullyDecoded);
    if (!c.isEmpty())
      color = QColor(c);
    const QString f = query.queryItemValue("fill", QUrl::FullyDecoded);
    if (!f.isEmpty())
      fill = QColor(f);
    radius = query.queryItemValue("radius").toDouble();
    width = query.queryItemValue("width").toDouble();
  }

  const int w = requestedSize.width() > 0 ? requestedSize.width() : 24;
  const int h = requestedSize.height() > 0 ? requestedSize.height() : 24;

  QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);

  if (fill.isValid()) {
    const qreal scale = width > 0 ? w / width : 1;
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(0, 0, w, h), radius * scale, radius * scale);
  }

  paintIcon(img, name, color);

  if (size)
    *size = img.size();
  return img;
}

void PhIconProvider::install(QQmlEngine *engine) {
  if (engine && !engine->imageProvider(providerId))
    engine->addImageProvider(providerId, new PhIconProvider);
}

QIcon PhIconProvider::icon(const QString &name, const QColor &color, int size) {
  // Twice the size, to be sharp on a high density screen; QIcon scales it.
  QImage img(size * 2, size * 2, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  paintIcon(img, name, color);
  return QIcon(QPixmap::fromImage(img));
}

bool PhIconProvider::isIcon(const QString &name) {
  return partsOf(name).has_value();
}
