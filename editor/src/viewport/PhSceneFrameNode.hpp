#pragma once

#include <PhSceneRuntime.hpp>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <memory>

class QQuickItem;
class QQuickWindow;
class QSGPlainTexture;

// The scene-graph node every scene view presents through: it takes the
// runtime's latest CPU frame and puts it on screen. What differs between views
// is which frame they ask the runtime for and where they place it, and both of
// those are arguments here -- so there is one of these rather than one per
// view.
class PhSceneFrameNode : public QSGTextureProvider,
                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  explicit PhSceneFrameNode(QQuickItem *item);
  ~PhSceneFrameNode() override;

  QSGTexture *texture() const override;

  // Upload `frame` if it is newer than what is shown, and place the node at
  // `rect`. A null or stale frame leaves the last image up, which is what keeps
  // a view from flickering between renders.
  void sync(const std::shared_ptr<const PhSceneRenderFrame> &frame,
            const QRectF &rect);

private:
  QQuickItem *_item = nullptr;
  QQuickWindow *_window = nullptr;

  // Reused across frames: the same GPU texture is kept and only its pixels are
  // re-uploaded, avoiding a per-frame texture alloc/free that jitters present.
  QSGPlainTexture *_plainTexture = nullptr;
  uint64_t _frameIndex = 0;
  // Kept alive so the QImage can wrap its pixels without a deep copy until the
  // next frame replaces it (the GPU upload completes before then).
  std::shared_ptr<const PhSceneRenderFrame> _frame;
};
