#include "PhSceneFrameNode.hpp"
#include "PhSharedFrameSurface.hpp"
#include <PhLog.hpp>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtQuick/private/qsgplaintexture_p.h>

PhSceneFrameNode::PhSceneFrameNode(QQuickItem *item, bool hasAlpha)
    : _item(item), _hasAlpha(hasAlpha) {
  _window = item ? item->window() : nullptr;
  setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
  setFiltering(QSGTexture::Linear);
}

PhSceneFrameNode::~PhSceneFrameNode() {
  delete _plainTexture;
  _shared.clear();
  _retired.clear();
}

void PhSceneFrameNode::SurfaceTextures::clear() {
  // The wrappers before the surface: they stand for its textures.
  qDeleteAll(textures);
  textures.clear();
  surface.reset();
}

QSGTexture *PhSceneFrameNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhSceneFrameNode::sync(
    const std::shared_ptr<const PhSceneRenderFrame> &frame, const QRectF &rect,
    const std::shared_ptr<PhSharedFrameSurface> &surface) {
  // A frame has gone by since these stopped being shown.
  _retired.clear();

  if (frame && frame->isValid()) {
    if (frame->sharedTargets)
      showShared(frame, surface);
    else if (frame->frameIndex != _frameIndex)
      showPixels(frame);
  }

  if (!QSGSimpleTextureNode::texture()) {
    // No engine frame has arrived yet. A QSGSimpleTextureNode with a null
    // texture makes the renderer call updateSampledImage() with no image, which
    // on the D3D12 RHI backend fails to build a pipeline and wedges the scene
    // graph until the next resize. Present a 1x1 transparent placeholder so the
    // node is always renderable; it is replaced the moment a real frame lands.
    QImage placeholder(1, 1, QImage::Format_RGBA8888);
    placeholder.fill(Qt::transparent);
    _plainTexture = new QSGPlainTexture();
    _plainTexture->setImage(placeholder);
    setTexture(_plainTexture);
  }
  setRect(rect);
}

void PhSceneFrameNode::showShared(
    const std::shared_ptr<const PhSceneRenderFrame> &frame,
    const std::shared_ptr<PhSharedFrameSurface> &surface) {
  // The frame says which textures it was drawn into. They are the ones
  // already on screen, or the view's current ones when it has just been given
  // new ones (a resize) -- or neither, when it has been resized again since:
  // then what is on screen stays until a frame for the newest size arrives.
  SurfaceTextures incoming;
  SurfaceTextures *textures = &_shared;
  if (surface && surface != _shared.surface &&
      frame->sharedTargets == surface->swapchain()) {
    incoming.surface = surface;
    incoming.textures.assign(surface->swapchain()->textureCount(), nullptr);
    textures = &incoming;
  } else if (!_shared.surface ||
             frame->sharedTargets != _shared.surface->swapchain()) {
    return;
  }

  // Once a frame, whether or not there is a new picture: this is also what
  // tells the runtime that the texture shown before has left the screen.
  const auto shown = textures->surface->swapchain()->acquireForRead();
  _frameIndex = frame->frameIndex;
  QSGTexture *wrapped = nullptr;
  if (shown.index >= 0) {
    QSGTexture *&slot = textures->textures[shown.index];
    if (!slot)
      slot = textures->surface->createTexture(shown.index, _window, _hasAlpha);
    wrapped = slot;
  }
  if (!wrapped) {
    // Nothing of the new surface can be shown yet: stay with the old one,
    // whose texture the node still points at.
    incoming.clear();
    return;
  }

  if (QSGSimpleTextureNode::texture() != wrapped) {
    setTexture(wrapped);
    markDirty(QSGNode::DirtyMaterial);
  }
  if (textures == &incoming) {
    // Said once per view, not once per resize: it is what tells a reader of
    // the log which way this view gets its pictures.
    if (!_sharedBefore) {
      _sharedBefore = true;
      PH_LOG_INFO("{} frames arrive as GPU textures shared with the engine "
                  "({}x{})",
                  _hasAlpha ? "Texture preview" : "Scene view",
                  incoming.surface->size().width(),
                  incoming.surface->size().height());
    }
    // Only now, with the node pointing at the new surface's texture.
    retireShared();
    _shared = std::move(incoming);
  }
  // The pixels' texture is not needed while the engine draws for us.
  delete _plainTexture;
  _plainTexture = nullptr;
  _frame.reset();
}

void PhSceneFrameNode::showPixels(
    const std::shared_ptr<const PhSceneRenderFrame> &frame) {
  // Retain the frame so the QImage can reference its pixels without a deep
  // copy; the texture's upload completes before _frame is replaced next sync.
  _frame = frame;
  QImage image(_frame->rgba.data(), _frame->width, _frame->height,
               _frame->width * 4, QImage::Format_RGBA8888);
  if (!_plainTexture)
    _plainTexture = new QSGPlainTexture();
  // Re-upload into the existing GPU texture (recreated only if the size
  // changes), instead of allocating a fresh texture every frame.
  _plainTexture->setHasAlphaChannel(false);
  _plainTexture->setImage(image);
  if (QSGSimpleTextureNode::texture() != _plainTexture)
    setTexture(_plainTexture);
  markDirty(QSGNode::DirtyMaterial);
  _frameIndex = frame->frameIndex;
  // The runtime has gone back to sending pixels: the shared textures are not
  // shown any more.
  retireShared();
}

void PhSceneFrameNode::retireShared() {
  if (!_shared.surface)
    return;
  _retired.clear();
  _retired = std::move(_shared);
  _shared = {};
  // Nothing else may ask for another frame once the scene holds still, and
  // the retired textures are only let go of on the next one.
  if (_item)
    QMetaObject::invokeMethod(_item, "update", Qt::QueuedConnection);
}
