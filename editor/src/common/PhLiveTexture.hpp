#pragma once

#include "viewport/PhSharedFrameSurface.hpp"
#include <gpu/PhGpuSharedSwapchain.hpp>

#include <QPointer>
#include <QQuickItem>
#include <memory>

class PhSceneFrameNode;
class PhTextureResource;

// An engine texture, shown live in a panel without its pixels ever coming to
// the CPU: each step the engine draws it into textures the panel shares with
// it (PhSharedFrameSurface), scaled to the size it is shown at.
//
// The other way to show one is PhLiveImageProvider -- read the texture back,
// hand the pixels to QML as an image, have them uploaded again. For a render
// texture that read-back waits on the GPU with the render lock held, thirty
// times a second for as long as the texture is selected. This is what replaces
// it wherever it can; where it cannot -- no shared textures under this
// renderer, or the engine on another GPU -- step() says so and the pixels are
// still there to fall back on.
//
// The feed is the half a model owns: which texture, and the stepping. The half
// that is on screen is PhLiveTexture below, which tells the feed what to draw
// for -- a device and a size -- and shows what it drew.
class PhLiveTextureFeed : public QObject {
  Q_OBJECT
  // Pictures are arriving as shared textures: whoever shows this feed has
  // nothing else to show.
  Q_PROPERTY(bool sharing READ sharing NOTIFY sharingChanged)

public:
  explicit PhLiveTextureFeed(QObject *parent = nullptr);
  ~PhLiveTextureFeed() override;

  // The texture to show; null shows nothing.
  void setTexture(std::shared_ptr<PhTextureResource> texture);

  // Draw the texture as it is now for whoever shows this feed, and publish
  // the picture drawn last step if the GPU has finished it. Never waits for
  // the GPU. GUI thread, as often as the texture is pumped.
  //
  // False while pictures are not arriving this way -- nothing is showing the
  // feed, the first has not been drawn yet, or they cannot be shared at all.
  // The caller shows pixels then.
  bool step();
  bool sharing() const { return _sharing; }

  // --- For the item showing the feed ---

  // What to draw for: the device the item's scene graph draws with, and the
  // item's size in pixels. A null device stops the drawing.
  void setDisplay(std::shared_ptr<PhSharedFrameSurface::Device> device,
                  const QSize &pixelSize);
  // The textures the pictures are drawn into, and which picture was published
  // last (0: none yet).
  const std::shared_ptr<PhSharedFrameSurface> &surface() const {
    return _surface;
  }
  uint64_t frameIndex() const { return _frameIndex; }

signals:
  void sharingChanged();
  // A new picture was published (or there is none any more): draw again.
  void frameReady();

private:
  void setSharing(bool sharing);
  void stopSharing();

  std::shared_ptr<PhTextureResource> _texture;
  std::shared_ptr<PhSharedFrameSurface::Device> _device;
  QSize _displaySize;
  std::shared_ptr<PhSharedFrameSurface> _surface;
  PhGpuSharedSwapchainWriter _writer;
  uint64_t _nextFrameIndex = 0;
  uint64_t _frameIndex = 0;
  bool _sharing = false;
  // The textures could not be made or opened: not tried again for this feed.
  bool _unavailable = false;
};

// Shows a PhLiveTextureFeed, fitted into the item with its proportions kept.
// Draws nothing while the feed is not sharing; `sharing` says which, so that
// whatever shows the pixels instead can stand in.
class PhLiveTexture : public QQuickItem {
  Q_OBJECT
  Q_PROPERTY(PhLiveTextureFeed *feed READ feed WRITE setFeed NOTIFY feedChanged)
  Q_PROPERTY(bool sharing READ sharing NOTIFY sharingChanged)

public:
  explicit PhLiveTexture(QQuickItem *parent = nullptr);
  ~PhLiveTexture() override;

  PhLiveTextureFeed *feed() const { return _feed; }
  void setFeed(PhLiveTextureFeed *feed);
  bool sharing() const { return _feed && _feed->sharing(); }

signals:
  void feedChanged();
  void sharingChanged();

protected:
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;
  void itemChange(ItemChange change, const ItemChangeData &value) override;
  void releaseResources() override;

private slots:
  void invalidateSceneGraph();

private:
  QSize pixelSize() const;

  QPointer<PhLiveTextureFeed> _feed;
  // The scene graph's device, taken the first time the item is drawn and
  // dropped when the scene graph goes (see PhSceneView).
  std::shared_ptr<PhSharedFrameSurface::Device> _device;
  bool _deviceUnavailable = false;
};
