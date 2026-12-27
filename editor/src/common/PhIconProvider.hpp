#pragma once

#include <QIcon>
#include <QQuickImageProvider>

class QQmlEngine;

// Renders the bundled Tabler icons for QML by name:
//   image://phicon/<name>                   (rendered as-is)
//   image://phicon/<name>?color=%23rrggbb   (tinted, for theming)
//
// A name may put two icons together, or fill one:
//   <icon>[.filled][+<badge>[@tl|tr|bl|br]]
//   keyframe.filled   keyframe+plus   search+plus@tl   volume+off
// The badge is another icon, small, in a corner (the bottom right one unless it
// says) that the icon makes room in; `off` strikes the icon through instead.
// Every place that takes the name of an icon takes these. Where Tabler draws
// the pair itself (zoom-in, folder-plus), that reads better at 16px.
class PhIconProvider : public QQuickImageProvider {
public:
  PhIconProvider();
  QImage requestImage(const QString &id, QSize *size,
                      const QSize &requestedSize) override;

  // Install a fresh provider on the engine (engine takes ownership). No-op if
  // already installed. Call for every QQuickWidget since each owns its engine.
  static void install(QQmlEngine *engine);

  // The same as a native QIcon (e.g. for dock tabs). An invalid `color` keeps
  // the icon black.
  static QIcon icon(const QString &name, const QColor &color = QColor(),
                    int size = 16);

  // Whether `name` is one that can be drawn: written as above, of icons that
  // are bundled.
  static bool isIcon(const QString &name);

  static constexpr const char *providerId = "phicon";
};
