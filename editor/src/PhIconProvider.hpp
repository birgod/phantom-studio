#pragma once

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

  static constexpr const char *providerId = "phicon";
};
