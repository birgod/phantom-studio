#pragma once

#include <scene/PhSceneRuntime.hpp>

#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <memory>
#include <vector>

class PhSharedFrameSurface;
class QQuickItem;
class QQuickWindow;
class QSGPlainTexture;

// The scene-graph node every scene view presents through: it takes the
// runtime's latest frame and puts it on screen. What differs between views
// is which frame they ask the runtime for and where they place it, and both of
// those are arguments here -- so there is one of these rather than one per
// view.
//
// A frame arrives one of two ways. Drawn into the view's own textures
// (PhSharedFrameSurface), it is shown as it is; sent as pixels, it is uploaded
// first. Which one is the runtime's to say, frame by frame, so both are taken.
class PhSceneFrameNode : public QSGTextureProvider,
                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  // `hasAlpha`: shared textures are blended over what is behind the node,
  // for a picture with transparency (a texture preview). A scene view's is
  // opaque, and drawn without blending.
  explicit PhSceneFrameNode(QQuickItem *item, bool hasAlpha = false);
  ~PhSceneFrameNode() override;

  QSGTexture *texture() const override;

  // Show `frame` if it is newer than what is shown, and place the node at
  // `rect`. A null or stale frame leaves the last image up, which is what keeps
  // a view from flickering between renders. `surface` is the textures the view
  // currently offers the runtime, null when it offers none.
  void sync(const std::shared_ptr<const PhSceneRenderFrame> &frame,
            const QRectF &rect,
            const std::shared_ptr<PhSharedFrameSurface> &surface);
  // The pixels of the picture shown; empty before there is one.
  QSize shownSize() const;
  // Where it lies instead, and which part of it (in its pixels).
  void place(const QRectF &rect, const QRectF &part);

private:
  // The textures of a surface as the scene graph has them, made as they are
  // first shown.
  struct SurfaceTextures {
    std::shared_ptr<PhSharedFrameSurface> surface;
    std::vector<QSGTexture *> textures;
    void clear();
  };

  void showShared(const std::shared_ptr<const PhSceneRenderFrame> &frame,
                  const std::shared_ptr<PhSharedFrameSurface> &surface);
  void showPixels(const std::shared_ptr<const PhSceneRenderFrame> &frame);
  // Let go of `_shared`'s textures a frame from now. The node must already
  // point at another texture.
  void retireShared();

  QQuickItem *_item = nullptr;
  QQuickWindow *_window = nullptr;
  bool _hasAlpha = false;

  // Reused across frames: the same GPU texture is kept and only its pixels are
  // re-uploaded, avoiding a per-frame texture alloc/free that jitters present.
  QSGPlainTexture *_plainTexture = nullptr;
  uint64_t _frameIndex = 0;
  // Kept alive so the QImage can wrap its pixels without a deep copy until the
  // next frame replaces it (the GPU upload completes before then).
  std::shared_ptr<const PhSceneRenderFrame> _frame;

  // The surface whose texture is on screen.
  SurfaceTextures _shared;
  bool _sharedBefore = false;
  // The one that was, until the last frame. Let go of a frame later: the frame
  // that sampled it may not have left the GPU queue before then.
  SurfaceTextures _retired;
};
