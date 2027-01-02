#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhCanvasTextureResource;
class PhGpuTexture;

/**
 * @brief A canvas's picture, asked for from outside its scene
 *
 * What PhCameraFeed is for a camera. The scene a canvas is in belongs to
 * another runtime, on another thread, and draws a canvas only for somebody: an
 * output, a view, a render texture. Holding a feed is being somebody. The
 * scene's runtime draws every canvas a feed is held of once in a step
 * (PhSceneComposite::renderCanvasTargets) and hands the picture over.
 *
 * Nothing is copied, and there is no size to ask for: what arrives is the
 * canvas's own texture, in the canvas's own size.
 *
 * Feeds are shared, and live as long as somebody holds them. One whose scene
 * stopped or closed keeps the last picture it had.
 */
class PH_API PhCanvasFeed {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasFeed(std::string sceneId, std::string canvasId);
  ~PhCanvasFeed();

  PhCanvasFeed(const PhCanvasFeed &) = delete;
  PhCanvasFeed &operator=(const PhCanvasFeed &) = delete;

  const std::string &sceneId() const;
  // The node's id.
  const std::string &canvasId() const;

  // What to draw with. Enabled for as long as the feed exists. ⚠️ Its GPU
  // texture is another one whenever the scene says so: take it under
  // PhGpuServer::renderMutex(), and keep it no longer than that.
  PhCanvasTextureResource &texture() const;
  // Whether there was a picture yet.
  bool hasFrame() const;

  // By the canvas's scene, under that same lock.
  void publish(std::shared_ptr<PhGpuTexture> picture);

  // The feed of this canvas: the one somebody has already, or a new one. Any
  // thread.
  static std::shared_ptr<PhCanvasFeed> acquire(const std::string &sceneId,
                                               const std::string &canvasId);
  // Those still held that this scene has to draw. Any thread.
  static std::vector<std::shared_ptr<PhCanvasFeed>>
  forScene(const std::string &sceneId);
};
