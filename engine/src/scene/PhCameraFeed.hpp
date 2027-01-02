#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhRenderTextureResource;
class PhViewPasses;

// A camera a feed can be asked of, as its scene last published it
// (PhScene::feedCameras): a 3D camera or projector, a 2D camera.
struct PH_API PhCameraFeedSource {
  std::string cameraId;
  std::string sceneId;
  // "Scene / Camera": what a dropdown shows for it.
  std::string label;
  // The node the camera is on: what dragging it from an outliner names.
  std::string nodeId;
  // The camera's resolution: what a layer showing it sizes and shapes its
  // picture by.
  int width = 0;
  int height = 0;
  // Whether a pointer on its picture is taken to its scene (PhScene::pointer):
  // a 2D camera's and a projector's is, a 3D camera's unless it is set to let
  // pointers through (PhCameraComponent3d::takesPointer).
  bool pointable = false;
  // Whether its scene says that it is seen through this one
  // (PhScene3d::runtimeCamera).
  bool isMain = false;
};

// What of a camera's picture a feed holds.
struct PhCameraFeedPicture {
  // A 3D scene's clear colour where the camera sees nothing, which is see-
  // through otherwise. A 2D camera has a background of its own.
  bool background = false;
  // Linear light in floats, of a 3D camera, rather than an SDR signal.
  bool light = false;
  // What the view holds besides, of a 3D camera (PhCameraFeed::passes).
  bool passes = false;

  bool operator==(const PhCameraFeedPicture &) const = default;
};

/**
 * @brief A camera's picture, asked for from outside its scene
 *
 * A layer showing a camera (PhCameraSourceLayerComponent) cannot draw the
 * camera's scene itself: that scene belongs to another runtime, on another
 * thread. So the layer asks for a feed -- this camera of this scene, at this
 * size -- and the scene's runtime draws every feed asked of it in its
 * offscreen pass (PhScene::renderOffscreenCameras), into the feed's own render
 * texture, which the layer then shows. 3D and 2D scenes both answer.
 *
 * A render texture asset does the same job and still has its own: a
 * material can sample one, and one texture can be shown in many places. A feed
 * is the texture nobody has to make -- sized to where it is shown, and gone
 * once nothing shows it.
 *
 * Feeds are shared: everything asking for the same camera at the same size
 * gets one feed and one render. A feed lives as long as somebody holds it; the
 * registry only keeps weak references, so a scene draws exactly the feeds that
 * are still wanted.
 */
class PH_API PhCameraFeed {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraFeed(std::string sceneId, std::string cameraId, int width, int height,
               PhCameraFeedPicture picture = {});
  ~PhCameraFeed();

  PhCameraFeed(const PhCameraFeed &) = delete;
  PhCameraFeed &operator=(const PhCameraFeed &) = delete;

  const std::string &sceneId() const;
  // The camera component's id.
  const std::string &cameraId() const;
  int width() const;
  int height() const;
  PhCameraFeedPicture picture() const;

  // Drawn into by the camera's scene, shown by whoever holds the feed. Enabled
  // for as long as the feed exists.
  PhRenderTextureResource &texture() const;
  // Drawn with it where the picture asks for them; null where it does not.
  // ⚠️ They have no texture before the first frame, nor of a camera whose lens
  // bends its picture or that has both eyes in it.
  PhViewPasses *passes() const;

  // Whether the scene has drawn into it yet. Until then the texture holds
  // nothing worth showing -- a new colour target is not even cleared.
  bool hasFrame() const;
  void markFrame();
  // How many frames the scene has drawn into it: what tells whoever reads the
  // texture back (a detector) that there is a new picture.
  uint64_t frameCount() const;

  // The feed for this camera at this size: an existing one when somebody
  // already asked for the same, a new one otherwise. Any thread.
  static std::shared_ptr<PhCameraFeed>
  acquire(const std::string &sceneId, const std::string &cameraId, int width,
          int height, PhCameraFeedPicture picture = {});
  // The feeds still held that this scene has to draw. Any thread.
  static std::vector<std::shared_ptr<PhCameraFeed>>
  forScene(const std::string &sceneId);

  // The cameras there are to ask for, kept here by each scene's runtime as
  // it publishes its objects. ⚠️ Read from here, never from the scene server:
  // what reads them -- a layer's dropdown -- is asked while its own scene is
  // publishing, and the server can be holding its lock around exactly that
  // (registering a scene creates its runtime, which publishes at once).
  static void publishCameras(const std::string &sceneId,
                             std::vector<PhCameraFeedSource> cameras);
  static void forgetScene(const std::string &sceneId);
  static std::vector<PhCameraFeedSource> availableCameras();
  // The camera an id names -- the camera's own, or the node it is on -- or
  // nothing when no open scene has it.
  static std::optional<PhCameraFeedSource> findCamera(const std::string &id);
};
