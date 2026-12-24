#include "common/PhLiveImageProvider.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>

#include <QHash>
#include <QMutex>
#include <QQmlEngine>

namespace {

struct Entry {
  std::shared_ptr<const PhImage> image;
  quint64 version = 0;
};

QMutex &registryMutex() {
  static QMutex mutex;
  return mutex;
}

QHash<QString, Entry> &registry() {
  static QHash<QString, Entry> entries;
  return entries;
}

// The frame's own pixels seen as a QImage, without copying them.
QImage viewOf(const PhImage &image) {
  if (image.lightCurve())
    return {}; // a camera's log, which has to be converted
  switch (image.format()) {
  case PhPixelFormat::RGBA8:
    return QImage(image.data(), image.width(), image.height(),
                  image.width() * 4, QImage::Format_RGBA8888);
  case PhPixelFormat::RGB8:
    return QImage(image.data(), image.width(), image.height(),
                  image.width() * 3, QImage::Format_RGB888);
  case PhPixelFormat::R8:
    return QImage(image.data(), image.width(), image.height(), image.width(),
                  QImage::Format_Grayscale8);
  default:
    return {};
  }
}

// Deep-copies into a QImage so the shared frame can be replaced concurrently,
// shrunk to `requestedSize` when one is asked for. Scaling reads the frame
// straight into the smaller copy: a camera frame shown as a node thumbnail is
// never copied whole first.
QImage toQImage(const PhImage &image, const QSize &requestedSize) {
  QImage view = viewOf(image);
  if (view.isNull()) {
    const auto converted = PhImageOps::convert(image, PhPixelFormat::RGBA8);
    return converted ? toQImage(*converted, requestedSize) : QImage();
  }
  if (!requestedSize.isEmpty() &&
      view.size().scaled(requestedSize, Qt::KeepAspectRatio) != view.size())
    return view.scaled(requestedSize, Qt::KeepAspectRatio,
                       Qt::SmoothTransformation);
  return view.copy();
}

} // namespace

PhLiveImageProvider::PhLiveImageProvider()
    : QQuickImageProvider(QQuickImageProvider::Image) {}

QImage PhLiveImageProvider::requestImage(const QString &id, QSize *size,
                                         const QSize &requestedSize) {
  QString key = id;
  if (const int q = id.indexOf('?'); q >= 0)
    key = id.left(q);

  std::shared_ptr<const PhImage> frame;
  {
    QMutexLocker lock(&registryMutex());
    frame = registry().value(key).image;
  }
  if (!frame || !frame->isValid())
    return {};

  QImage img = toQImage(*frame, requestedSize);
  if (size)
    *size = img.size();
  return img;
}

void PhLiveImageProvider::publish(const QString &key,
                                  std::shared_ptr<const PhImage> image) {
  if (!image) {
    unpublish(key);
    return;
  }
  QMutexLocker lock(&registryMutex());
  Entry &entry = registry()[key];
  entry.image = std::move(image);
  ++entry.version;
}

void PhLiveImageProvider::unpublish(const QString &key) {
  QMutexLocker lock(&registryMutex());
  registry().remove(key);
}

QString PhLiveImageProvider::urlFor(const QString &key) {
  QMutexLocker lock(&registryMutex());
  const auto it = registry().constFind(key);
  if (it == registry().constEnd())
    return {};
  return QStringLiteral("image://%1/%2?v=%3")
      .arg(QLatin1String(providerId), key)
      .arg(it->version);
}

void PhLiveImageProvider::install(QQmlEngine *engine) {
  if (engine && !engine->imageProvider(providerId))
    engine->addImageProvider(providerId, new PhLiveImageProvider);
}
