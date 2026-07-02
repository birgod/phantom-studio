#pragma once

#include <QQuickImageProvider>
#include <memory>

class PhImage;
class QQmlEngine;

// Serves live engine images (shared_ptr<const PhImage>) to QML by key:
//   image://phlive/<key>?v=<version>
// Publishers (graph node previews, property previews) publish a frame under a
// stable key; the version in the URL busts QML's cache, so binding Image.source
// to urlFor(key) after each publish refreshes the picture. The registry is
// process-wide: every QQuickWidget engine sees the same keys.
class PhLiveImageProvider : public QQuickImageProvider {
public:
  PhLiveImageProvider();
  QImage requestImage(const QString &id, QSize *size,
                      const QSize &requestedSize) override;

  // Store/replace the frame under key and bump its version. The image is
  // shared, not copied; treat it as immutable. Null image unpublishes.
  static void publish(const QString &key, std::shared_ptr<const PhImage> image);
  static void unpublish(const QString &key);

  // Cache-busted source URL for the current frame; empty when unpublished.
  static QString urlFor(const QString &key);

  // Install a fresh provider on the engine (engine takes ownership). No-op if
  // already installed. Call for every QQuickWidget since each owns its engine.
  static void install(QQmlEngine *engine);

  static constexpr const char *providerId = "phlive";
};
