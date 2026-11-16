#include "common/PhLiveTexture.hpp"

#include "PhEditor.hpp"
#include "viewport/PhSceneFrameNode.hpp"
#include <PhEngine.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhPremultipliedBlit.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QQuickWindow>
#include <QtQml>
#include <algorithm>
#include <chrono>
#include <mutex>

PhLiveTextureFeed::PhLiveTextureFeed(QObject *parent) : QObject(parent) {}

PhLiveTextureFeed::~PhLiveTextureFeed() = default;

void PhLiveTextureFeed::setTexture(std::shared_ptr<PhTextureResource> texture) {
  if (_texture == texture)
    return;
  _texture = std::move(texture);
  // Pictures of the texture before are not pictures of this one.
  stopSharing();
}

void PhLiveTextureFeed::setDisplay(
    std::shared_ptr<PhSharedFrameSurface::Device> device,
    const QSize &pixelSize) {
  if (_device != device) {
    _device = std::move(device);
    // Textures made on another device are no use to this one; and with none
    // there is nobody to draw for.
    _unavailable = false;
    stopSharing();
  }
  _displaySize = pixelSize;
}

void PhLiveTextureFeed::setSharing(bool sharing) {
  if (_sharing == sharing)
    return;
  _sharing = sharing;
  emit sharingChanged();
}

void PhLiveTextureFeed::stopSharing() {
  _writer.release();
  _surface.reset();
  _frameIndex = 0;
  setSharing(false);
  emit frameReady();
}

bool PhLiveTextureFeed::step() {
  if (!_texture || !_device || _unavailable || _displaySize.isEmpty())
    return false;
  auto *gs = PhEditor::engine().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = gs ? gs->getDevice() : nullptr;
  if (!device)
    return false;

  // A scene may be drawing: it is not kept waiting, and neither is the GUI.
  // The picture is drawn on a later step instead.
  std::unique_lock gpuLock(PhGpuServer::renderMutex(),
                           std::chrono::milliseconds(2));
  if (!gpuLock.owns_lock())
    return _sharing;

  if (_writer.publish()) {
    _frameIndex = _writer.publishedFrameIndex();
    setSharing(true);
    emit frameReady();
  }

  // A render texture nothing is drawing into still follows its settings, as
  // it does when it is read back (PhRenderTextureResource::acquireImage).
  if (auto *renderTexture =
          dynamic_cast<PhRenderTextureResource *>(_texture.get()))
    renderTexture->syncTargets();
  PhGpuTexture *source = _texture->getGpuTexture();
  PhGpuSampler *sampler = _texture->getGpuSampler();
  if (!source || !source->isValid() || !sampler)
    return _sharing;

  // Drawn at the size it is shown at, and never larger than it is: a 4K
  // target in a panel a few hundred pixels wide is a few hundred pixels' work.
  const QSize sourceSize(static_cast<int>(source->width()),
                         static_cast<int>(source->height()));
  QSize size = sourceSize.scaled(_displaySize, Qt::KeepAspectRatio)
                   .boundedTo(sourceSize)
                   .expandedTo(QSize(1, 1));
  if (!_surface || _surface->size() != size) {
    auto surface = PhSharedFrameSurface::create(_device, size);
    if (!surface) {
      _unavailable = true;
      gpuLock.unlock();
      stopSharing();
      return false;
    }
    _surface = std::move(surface);
  }
  if (!_writer.bind(_surface->swapchain(), *device)) {
    // The engine is on another GPU than this panel. So is every other panel.
    PhSharedFrameSurface::noteEngineRefused();
    _unavailable = true;
    gpuLock.unlock();
    stopSharing();
    return false;
  }

  if (PhGpuTexture *target = _writer.begin()) {
    auto commandBuffer = device->acquireCommandBuffer();
    if (commandBuffer &&
        PhPremultipliedBlit::draw(*commandBuffer, *source, *sampler, *target) &&
        target->submitWrite(*commandBuffer))
      _writer.commit(++_nextFrameIndex);
    else
      _writer.cancel();
  }
  return _sharing;
}

PhLiveTexture::PhLiveTexture(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
}

PhLiveTexture::~PhLiveTexture() {
  if (_feed)
    _feed->setDisplay(nullptr, {});
}

void PhLiveTexture::setFeed(PhLiveTextureFeed *feed) {
  if (_feed == feed)
    return;
  if (_feed) {
    _feed->disconnect(this);
    _feed->setDisplay(nullptr, {});
  }
  _feed = feed;
  if (_feed) {
    connect(_feed, &PhLiveTextureFeed::frameReady, this, &QQuickItem::update);
    connect(_feed, &PhLiveTextureFeed::sharingChanged, this,
            &PhLiveTexture::sharingChanged);
    _feed->setDisplay(_device, pixelSize());
  }
  emit feedChanged();
  emit sharingChanged();
  update();
}

QSize PhLiveTexture::pixelSize() const {
  const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
  return (QSizeF(width(), height()) * dpr).toSize();
}

void PhLiveTexture::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (_feed)
    _feed->setDisplay(_device, pixelSize());
  update();
}

void PhLiveTexture::itemChange(ItemChange change, const ItemChangeData &value) {
  QQuickItem::itemChange(change, value);
  if (change == ItemSceneChange && value.window)
    connect(value.window, &QQuickWindow::sceneGraphInvalidated, this,
            &PhLiveTexture::invalidateSceneGraph,
            static_cast<Qt::ConnectionType>(Qt::DirectConnection |
                                            Qt::UniqueConnection));
}

void PhLiveTexture::invalidateSceneGraph() {
  // The device goes with the scene graph; the next is asked for when the item
  // is next drawn.
  _device.reset();
  _deviceUnavailable = false;
  if (_feed)
    _feed->setDisplay(nullptr, {});
}

void PhLiveTexture::releaseResources() { invalidateSceneGraph(); }

QSGNode *PhLiveTexture::updatePaintNode(QSGNode *oldNode,
                                        UpdatePaintNodeData *) {
  auto *node = static_cast<PhSceneFrameNode *>(oldNode);
  if (!_feed) {
    delete node;
    return nullptr;
  }

  // The first time the item is drawn is the first time there is a device to
  // make the feed's textures on.
  if (!_device && !_deviceUnavailable) {
    _device = PhSharedFrameSurface::deviceOf(window());
    _deviceUnavailable = !_device;
    _feed->setDisplay(_device, pixelSize());
  }

  const auto &surface = _feed->surface();
  if (!surface || _feed->frameIndex() == 0) {
    // Nothing of this feed to show: whatever was on screen was of another
    // texture, or of none.
    delete node;
    return nullptr;
  }

  if (!node)
    node = new PhSceneFrameNode(this, /*hasAlpha=*/true);

  // What the node takes is a frame saying which textures the picture is in;
  // a scene's runtime publishes those, and here the feed stands in for one.
  auto frame = std::make_shared<PhSceneRenderFrame>();
  frame->viewportId = 1;
  frame->frameIndex = _feed->frameIndex();
  frame->width = surface->size().width();
  frame->height = surface->size().height();
  frame->sharedTargets = surface->swapchain();

  const QSizeF fitted =
      QSizeF(surface->size())
          .scaled(QSizeF(width(), height()), Qt::KeepAspectRatio);
  const QRectF rect((width() - fitted.width()) / 2,
                    (height() - fitted.height()) / 2, fitted.width(),
                    fitted.height());
  node->sync(frame, rect, surface);
  return node;
}

static void registerQmlTypes_PhLiveTexture() {
  qmlRegisterType<PhLiveTexture>("Phantom", 1, 0, "PhLiveTexture");
  qmlRegisterUncreatableType<PhLiveTextureFeed>(
      "Phantom", 1, 0, "PhLiveTextureFeed",
      QStringLiteral("Made by the model that owns the texture"));
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhLiveTexture)
