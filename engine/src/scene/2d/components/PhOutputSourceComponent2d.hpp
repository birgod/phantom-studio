#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhTextureProvider2d.hpp"
#include <memory>
#include <string>

class PhTextureResource;

/**
 * @brief What an output shows: a canvas from this scene, or a texture
 *
 * The routing, and it is one field. Both ends are in the same scene, so the
 * reference is a node id and the whole of it is visible in one viewport --
 * the canvas being drawn and the output showing it, side by side. That is the
 * point: routing you can see rather than read.
 *
 * Everything else about the layer -- where on the output, cropped how, warped,
 * blended -- is the ordinary 2D components beside this one.
 *
 * The reference points one way. The canvas is not told it is being shown and
 * holds nothing pointing back, so deleting the output leaves the content
 * exactly as it was.
 */
class PH_API PhOutputSourceComponent2d : public PhComponent2d,
                                         public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputSourceComponent2d();
  ~PhOutputSourceComponent2d() override;

  PhOutputSourceComponent2d(const PhOutputSourceComponent2d &) = delete;
  PhOutputSourceComponent2d &
  operator=(const PhOutputSourceComponent2d &) = delete;

  // The canvas node in this scene whose picture to show.
  void setSourceCanvas(const std::string &nodeId);
  const std::string &getSourceCanvas() const;

  // Or a texture asset: a 3D camera's render target, a movie, a camera, a
  // stream. Used when no canvas is named -- a named canvas wins, so there is
  // one answer rather than two competing ones.
  void setSourceTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getSourceTexture() const;

  // The canvas nodes of this scene, for the property dropdown. Outputs are
  // excluded: an output showing an output is a loop, and never what was meant.
  std::string getSourceCanvasOptions() const;

  PhTextureResource *texture() const override;

  bool hasLiveContent() const override { return true; }
  void onUpdateContent() override;
  void onUnload() override;
};
