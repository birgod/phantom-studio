#include "common/PhDragPreviewProvider.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QQmlEngine>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>

namespace {

// Logical pixels; the image is drawn at the screen's ratio on top of these.
constexpr qreal kPad = 6;
constexpr qreal kSwatch = 32;
constexpr qreal kGap = 8;
constexpr qreal kMaxText = 200;
constexpr qreal kRadius = 6;
// How far each card of a stack sits behind the one in front.
constexpr qreal kStackStep = 3;
constexpr qreal kBadge = 16;

QColor themeColor(const char *key, const QColor &fallback) {
  const PhTheme *theme = PhEditor::getInstance().theme();
  return theme ? theme->color(QString::fromLatin1(key), fallback) : fallback;
}

qreal themeScale() {
  const PhTheme *theme = PhEditor::getInstance().theme();
  return theme ? theme->scale() : 1.0;
}

} // namespace

PhDragPreviewProvider::PhDragPreviewProvider()
    : QQuickImageProvider(QQuickImageProvider::Image) {}

QString PhDragPreviewProvider::urlFor(const QVariantMap &spec) {
  // Spelled out by hand rather than with QUrlQuery: a thumbnail is itself a
  // URL with a query, and every '&', '=', '?' and '#' in a value has to stay
  // inside that value.
  QString query;
  auto add = [&](const char *key, const QString &value) {
    if (value.isEmpty())
      return;
    if (!query.isEmpty())
      query += '&';
    query += QString::fromLatin1(key) + '=' +
             QString::fromLatin1(QUrl::toPercentEncoding(value));
  };
  add("title", spec.value("title").toString());
  add("count", QString::number(std::max(1, spec.value("count").toInt())));
  add("icon", spec.value("icon").toString());
  add("color", spec.value("color").toString());
  add("thumbnail", spec.value("thumbnail").toString());
  // The picture is cached by URL; a theme change has to make a new one.
  if (const PhTheme *theme = PhEditor::getInstance().theme())
    add("theme", theme->id());
  return QStringLiteral("image://%1/card?%2")
      .arg(QString::fromLatin1(providerId), query);
}

QImage PhDragPreviewProvider::requestImage(const QString &id, QSize *size,
                                           const QSize &) {
  const qsizetype q = id.indexOf('?');
  const QUrlQuery query(q >= 0 ? id.mid(q + 1) : QString());
  auto value = [&](const char *key) {
    return query.queryItemValue(QString::fromLatin1(key), QUrl::FullyDecoded);
  };
  const QString title = value("title");
  const int count = std::max(1, value("count").toInt());
  const QString icon = value("icon");
  const QColor swatchColor = QColor(value("color")).isValid()
                                 ? QColor(value("color"))
                                 : themeColor("asset.default", Qt::gray);

  const qreal scale = themeScale();
  QFont titleFont = QGuiApplication::font();
  titleFont.setPixelSize(qRound(12 * scale));
  QFont noteFont = titleFont;
  noteFont.setPixelSize(qRound(10 * scale));
  const QFontMetricsF titleMetrics(titleFont);
  const QFontMetricsF noteMetrics(noteFont);
  const QString note =
      count > 1 ? QObject::tr("%1 items").arg(count) : QString();
  const QString shownTitle =
      titleMetrics.elidedText(title, Qt::ElideMiddle, kMaxText * scale);
  const qreal textWidth =
      std::max(titleMetrics.horizontalAdvance(shownTitle),
               note.isEmpty() ? 0.0 : noteMetrics.horizontalAdvance(note));

  const qreal pad = kPad * scale;
  const qreal swatch = kSwatch * scale;
  const QSizeF card(pad + swatch + kGap * scale + std::ceil(textWidth) +
                        pad * 2,
                    swatch + pad * 2);
  // A set is a stack: up to two cards behind the front one.
  const int behind = std::min(count - 1, 2);
  const qreal step = kStackStep * scale;
  const QSizeF logical(card.width() + behind * step,
                       card.height() + behind * step);

  const qreal dpr = qGuiApp ? qGuiApp->devicePixelRatio() : 1.0;
  QImage img((logical * dpr).toSize(), QImage::Format_ARGB32_Premultiplied);
  img.setDevicePixelRatio(dpr);
  img.fill(Qt::transparent);

  const QColor surface = themeColor("overlay", QColor(0x2a, 0x2a, 0x2a));
  const QColor accent = themeColor("accent", QColor(0x4e, 0xc9, 0xb0));
  const QColor border = themeColor("border", QColor(0x45, 0x45, 0x45));

  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);

  for (int i = behind; i > 0; --i) {
    QColor back = surface.darker(100 + 15 * i);
    p.setPen(QPen(border, 1));
    p.setBrush(back);
    p.drawRoundedRect(QRectF(QPointF(i * step, i * step), card)
                          .adjusted(0.5, 0.5, -0.5, -0.5),
                      kRadius * scale, kRadius * scale);
  }

  // The front card: slightly see-through, so what is under the cursor shows.
  QColor front = surface;
  front.setAlpha(240);
  p.setPen(QPen(accent, 1));
  p.setBrush(front);
  p.drawRoundedRect(QRectF(QPointF(0, 0), card).adjusted(0.5, 0.5, -0.5, -0.5),
                    kRadius * scale, kRadius * scale);

  // Swatch: the thumbnail when there is one, else the icon on the type colour.
  const QRectF swatchRect(pad, pad, swatch, swatch);
  QPainterPath swatchPath;
  swatchPath.addRoundedRect(swatchRect, 4 * scale, 4 * scale);
  p.save();
  p.setClipPath(swatchPath);
  p.fillRect(swatchRect, swatchColor);
  const QString thumbnail = value("thumbnail");
  QImage thumb;
  if (!thumbnail.isEmpty())
    thumb.load(QUrl(thumbnail).toLocalFile());
  if (!thumb.isNull()) {
    const QSizeF fitted =
        QSizeF(thumb.size()).scaled(swatchRect.size(), Qt::KeepAspectRatio);
    p.drawImage(QRectF(swatchRect.center() -
                           QPointF(fitted.width() / 2, fitted.height() / 2),
                       fitted),
                thumb);
  } else if (!icon.isEmpty()) {
    const qreal iconSize = swatch * 0.56;
    PhIconProvider icons;
    const QImage glyph = icons.requestImage(
        icon + QStringLiteral("?color=%23ffffff"), nullptr,
        QSize(qRound(iconSize * dpr), qRound(iconSize * dpr)));
    p.drawImage(
        QRectF(swatchRect.center() - QPointF(iconSize / 2, iconSize / 2),
               QSizeF(iconSize, iconSize)),
        glyph);
  }
  p.restore();

  // Name, with the count under it for a set.
  const qreal textX = pad + swatch + kGap * scale;
  p.setPen(themeColor("text", QColor(0xcc, 0xcc, 0xcc)));
  p.setFont(titleFont);
  if (note.isEmpty()) {
    p.drawText(QRectF(textX, 0, textWidth + pad, card.height()),
               Qt::AlignLeft | Qt::AlignVCenter, shownTitle);
  } else {
    const qreal block = titleMetrics.height() + noteMetrics.height();
    const qreal top = (card.height() - block) / 2;
    p.drawText(QRectF(textX, top, textWidth + pad, titleMetrics.height()),
               Qt::AlignLeft | Qt::AlignVCenter, shownTitle);
    p.setPen(themeColor("textMuted", QColor(0xaa, 0xaa, 0xaa)));
    p.setFont(noteFont);
    p.drawText(QRectF(textX, top + titleMetrics.height(), textWidth + pad,
                      noteMetrics.height()),
               Qt::AlignLeft | Qt::AlignVCenter, note);

    // The count on the swatch's corner, as a mail badge.
    const qreal badge = kBadge * scale;
    const QRectF badgeRect(swatchRect.right() - badge * 0.6,
                           swatchRect.top() - badge * 0.3, badge, badge);
    p.setPen(QPen(surface, 1.5));
    p.setBrush(accent);
    p.drawEllipse(badgeRect);
    QFont badgeFont = noteFont;
    badgeFont.setBold(true);
    p.setFont(badgeFont);
    p.setPen(themeColor("textOnAccent", QColor(0x1e, 0x1e, 0x1e)));
    p.drawText(badgeRect, Qt::AlignCenter,
               count > 99 ? QStringLiteral("99+") : QString::number(count));
  }
  p.end();

  if (size)
    *size = img.size();
  return img;
}

void PhDragPreviewProvider::install(QQmlEngine *engine) {
  if (engine && !engine->imageProvider(providerId))
    engine->addImageProvider(providerId, new PhDragPreviewProvider);
}
