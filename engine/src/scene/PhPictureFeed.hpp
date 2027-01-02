#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhSceneProgram.hpp"

#include <memory>

class PhCameraFeed;
class PhCanvasFeed;
class PhTextureResource;

/**
 * @brief A picture of another scene, and what brings it here
 *
 * A canvas (PhCanvasFeed) or what a camera sees (PhCameraFeed), asked for in
 * the same way. Copied, both hold the same feed; the last one to let go of it
 * has the other scene stop drawing it.
 */
struct PH_API PhPictureFeed {
  PhScenePicture picture;
  std::shared_ptr<PhCanvasFeed> canvas;
  std::shared_ptr<PhCameraFeed> camera;
  // The camera's in the size it was asked for last, until it has a picture: a
  // resize would otherwise show nothing in between.
  std::shared_ptr<PhCameraFeed> resized;

  bool hasFrame() const;
  PhTextureResource *texture() const; // null without a frame
  // In pixels; 0 by 0 without.
  PhVector2f size() const;
  // Asks for it. The size is a camera's: a canvas has its own. `background`
  // fills in the clear colour of a 3D camera's scene where it sees nothing.
  void seek(int width, int height, bool background);
};