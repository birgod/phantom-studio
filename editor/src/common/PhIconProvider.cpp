#include "PhIconProvider.hpp"

#include <QColor>
#include <QPainter>
#include <QPixmap>
#include <QQmlEngine>
#include <QSvgRenderer>
#include <QUrlQuery>

PhIconProvider::PhIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image) {}

QImage PhIconProvider::requestImage(const QString &id, QSize *size,
                                    const QSize &requestedSize) {
  QString name = id;
  QColor color;
  if (const int q = id.indexOf('?'); q >= 0) {
    name = id.left(q);
    const QUrlQuery query(id.mid(q + 1));
    const QString c = query.queryItemValue("color", QUrl::FullyDecoded);
    if (!c.isEmpty())
      color = QColor(c);
  }

  const int w = requestedSize.width() > 0 ? requestedSize.width() : 24;
  const int h = requestedSize.height() > 0 ? requestedSize.height() : 24;

  QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);

  if (!name.isEmpty()) {
    QSvgRenderer renderer(QStringLiteral(":/icons/%1.svg").arg(name));
    if (renderer.isValid()) {
      QPainter p(&img);
      p.setRenderHint(QPainter::Antialiasing, true);
      renderer.render(&p);
      // Tabler strokes use currentColor (rendered as black); tint preserving
      // alpha.
      if (color.isValid()) {
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(img.rect(), color);
      }
    }
  }

  if (size)
    *size = img.size();
  return img;
}

void PhIconProvider::install(QQmlEngine *engine) {
  if (engine && !engine->imageProvider(providerId))
    engine->addImageProvider(providerId, new PhIconProvider);
}

QIcon PhIconProvider::icon(const QString &name, const QColor &color, int size) {
  // Render at 2x for crisp tab icons on hiDPI; QIcon scales to the requested
  // size. Mirrors requestImage()'s tint (Tabler strokes use currentColor).
  QImage img(size * 2, size * 2, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);

  if (!name.isEmpty()) {
    QSvgRenderer renderer(QStringLiteral(":/icons/%1.svg").arg(name));
    if (renderer.isValid()) {
      QPainter p(&img);
      p.setRenderHint(QPainter::Antialiasing, true);
      renderer.render(&p);
      if (color.isValid()) {
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(img.rect(), color);
      }
    }
  }
  return QIcon(QPixmap::fromImage(img));
}
