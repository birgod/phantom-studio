#pragma once

#include <QIcon>
#include <QQuickImageProvider>

class QQmlEngine;

// Renders bundled Tabler SVG icons for QML by name:
//   image://phicon/<name>            (rendered as-is)
//   image://phicon/<name>?color=%23rrggbb   (tinted, for theming)
// QtSvg is the current backend; it can be swapped for the engine/ThorVG
// rasterizer later without touching QML call sites.
class PhIconProvider : public QQuickImageProvider {
public:
  PhIconProvider();
  QImage requestImage(const QString &id, QSize *size,
                      const QSize &requestedSize) override;

  // Install a fresh provider on the engine (engine takes ownership). No-op if
  // already installed. Call for every QQuickWidget since each owns its engine.
  static void install(QQmlEngine *engine);

  // Native QIcon for the same bundled Tabler SVG (e.g. for ADS dock tabs).
  // `color` tints the (currentColor) strokes; invalid color keeps the source.
  static QIcon icon(const QString &name, const QColor &color = QColor(),
                    int size = 16);

  static constexpr const char *providerId = "phicon";
};
