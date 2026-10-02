#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhTextureProvider2d.hpp"
#include <memory>
#include <string>

class PhCameraFeed;

/**
 * @brief A layer that shows a camera of a 3D scene
 *
 * The 3D scene is another scene, on another runtime, so the layer does not
 * draw it: it asks that scene for a feed (PhCameraFeed) of the camera at the
 * layer's own size, and shows what comes back. The picture therefore always
 * has the resolution and the shape of the place it is shown in -- the camera's
 * aspect is taken from the layer, not the other way round.
 *
 * What a render texture asset does, without the asset: nothing to create,
 * nothing to size, nothing to wire on two sides. The asset still has its own
 * uses -- a 3D material sampling the camera, one picture shown in many
 * places -- and a sprite shows it.
 *
 * The camera is the whole reference. Its id is unique across scenes, so the
 * scene it is in is found from it rather than chosen first -- one choice, from
 * every camera of every open 3D scene.
 *
 * Nothing is shown while the 3D scene is not loaded: it is only ever drawn by
 * its own runtime, and an unloaded scene has none.
 */
class PH_API PhCamera3dSourceComponent2d : public PhComponent2d,
                                           public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCamera3dSourceComponent2d();
  ~PhCamera3dSourceComponent2d() override;

  PhCamera3dSourceComponent2d(const PhCamera3dSourceComponent2d &) = delete;
  PhCamera3dSourceComponent2d &
  operator=(const PhCamera3dSourceComponent2d &) = delete;

  // The PhCameraComponent3d to show, by id.
  void setSourceCamera(const std::string &cameraId);
  const std::string &getSourceCamera() const;

  // Dropdown choices, "id\tscene / camera" per line: every camera of every
  // open 3D scene.
  std::string getSourceCameraOptions() const;

  // The size the picture is asked for at: the layer's, in the pixels of the
  // canvas it is drawn into.
  int pictureWidth() const;
  int pictureHeight() const;

  PhTextureResource *texture() const override;

  // The picture changes on the 3D scene's clock, not this one's.
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onUnload() override;
};
