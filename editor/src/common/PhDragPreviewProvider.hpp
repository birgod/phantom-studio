#pragma once

#include <QQuickImageProvider>
#include <QVariantMap>

class QQmlEngine;

// The picture that follows the cursor while something is dragged: a card with
// the thing's thumbnail (or its icon on its type colour) and its name, drawn
// as a stack with a count when a selection is dragged. Without one the OS
// shows a bare cursor, and nothing says a drag is under way at all.
//
//   image://phdrag/card?title=..&count=..&icon=..&color=..&thumbnail=..
//
// QML gets the URL from editor.dragPreview(spec) (see PhEditor), which is the
// only place the query is spelled. Drawn in the theme's colours, at the
// screen's pixel ratio.
class PhDragPreviewProvider : public QQuickImageProvider {
public:
  PhDragPreviewProvider();
  QImage requestImage(const QString &id, QSize *size,
                      const QSize &requestedSize) override;

  static QString urlFor(const QVariantMap &spec);

  // No-op if already installed. Call for every QQmlEngine that drags.
  static void install(QQmlEngine *engine);

  static constexpr const char *providerId = "phdrag";
};
