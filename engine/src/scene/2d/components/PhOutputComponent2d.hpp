#pragma once

#include "PhCanvasComponent2d.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhOutputResource;

/**
 * @brief A surface that leaves the machine: one device's picture
 *
 * A peer of PhCanvasComponent2d, not a property of one. The two are separate on
 * purpose: **a canvas is the resolution the content was authored at, and an
 * output is the resolution a device runs at.** Marking a canvas as an output
 * would weld those together, so changing the projector would change the surface
 * the artwork was drawn on. Keeping them apart puts a mapping in between --
 * which is where crop, fit, warp and edge blending live.
 *
 * It shares the canvas machinery (own render target at node size, children
 * composited into it) because "a surface that draws its children" is the same
 * mechanism either way. What differs is what it means and where it goes.
 *
 * Children are the layers: a PhOutputSourceComponent2d node shows a canvas from
 * this scene, and an edge-blend node multiplies a ramp over the result. So a
 * video wall, a multi-source stream and a soft-edged projector pair are all the
 * same shape -- an output with several children.
 *
 * Where it goes is one field: a PhOutputResource, the same way a media player
 * names a movie. That asset is the device -- its kind, its stream name, its
 * video mode, the mix it carries -- and two output nodes pointing at one asset
 * are two layers of one presentation.
 *
 * What is deliberately absent: which display, which card, what size on screen.
 * Those are facts about one machine, so they live in PhOutputBindings (User
 * scope) keyed by the device's asset id. Committing them would send the show to
 * the wrong screen on everyone else's computer.
 */
class PH_API PhOutputComponent2d : public PhCanvasComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputComponent2d();
  ~PhOutputComponent2d() override;

  PhOutputComponent2d(const PhOutputComponent2d &) = delete;
  PhOutputComponent2d &operator=(const PhOutputComponent2d &) = delete;

  // Off means the surface still draws -- you can see it and lay it out -- but
  // nothing is sent. **Off by default**: adding an output is the first act of
  // rigging one, and it should not put anything on a wall before it has been
  // pointed anywhere. During a show it is also how one node goes quiet without
  // taking the others with it.
  void setOutputEnabled(bool enabled);
  bool isOutputEnabled() const;

  // The device this surface goes out through. Null means nothing is sent:
  // an output being rigged is a surface you can see and lay out before it has
  // been pointed anywhere.
  void setTarget(PhSharedRef<PhOutputResource> target);
  PhSharedRef<PhOutputResource> getTarget() const;

  // The resolution this output runs at, in whole pixels -- a device has a
  // pixel count, not a fractional one, and typing 1920.0 to mean 1920 invites
  // a 1919.9997 nobody asked for. The surface *is* the resolution (it is the
  // node's size), so this is that same value under the name an output wants
  // for it, not a second copy to disagree with.
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const;

  // A new output is whatever its device runs at by default.
  PhVector2f preferredNodeSize() const override;

protected:
  // The device's, not a choice made here. Choosing the pixel layout the device
  // already speaks is what lets the read-back bytes go straight out, so it is
  // the device that has to answer -- BGRA for a capture card, RGBA for a
  // stream, and nobody asked to know which.
  PhGpuTextureFormat surfaceFormat() const override;

  void onLoad() override;
  void onUnload() override;
};
