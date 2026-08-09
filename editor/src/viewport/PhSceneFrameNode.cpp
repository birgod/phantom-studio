#include "PhSceneFrameNode.hpp"
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtQuick/private/qsgplaintexture_p.h>

PhSceneFrameNode::PhSceneFrameNode(QQuickItem *item) : _item(item) {
  _window = item ? item->window() : nullptr;
}

PhSceneFrameNode::~PhSceneFrameNode() { delete _plainTexture; }

QSGTexture *PhSceneFrameNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhSceneFrameNode::sync(
    const std::shared_ptr<const PhSceneRenderFrame> &frame,
    const QRectF &rect) {
  if (frame && frame->isValid() && frame->frameIndex != _frameIndex) {
    // Retain the frame so the QImage can reference its pixels without a deep
    // copy; the texture's upload completes before _frame is replaced next sync.
    _frame = frame;
    QImage image(_frame->rgba.data(), _frame->width, _frame->height,
                 _frame->width * 4, QImage::Format_RGBA8888);
    if (!_plainTexture) {
      _plainTexture = new QSGPlainTexture();
      setTexture(_plainTexture);
      setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
      setFiltering(QSGTexture::Linear);
    }
    // Re-upload into the existing GPU texture (recreated only if the size
    // changes), instead of allocating a fresh texture every frame.
    _plainTexture->setHasAlphaChannel(false);
    _plainTexture->setImage(image);
    markDirty(QSGNode::DirtyMaterial);
    _frameIndex = frame->frameIndex;
  } else if (!_plainTexture) {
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
    setFiltering(QSGTexture::Linear);
  }
  setRect(rect);
}
