#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;

// A picture painted by hand, black and white with soft edges: where to look,
// drawn as a shape no box or ring makes. It is a texture, so a Sprite shows it
// and a mask input (Find Blobs, Detect Corners) takes it; a tracking zone lays
// it over its box, and only the white part holds.
//
// Paint in its preview: drag to paint white, with Shift to paint black. Each
// stroke is one edit of `picture` (a PNG, in the asset), so it is undone as one
// and saved with the asset.
class PH_API PhPaintMaskResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPaintMaskResource();
  ~PhPaintMaskResource() override;

  int getWidth() const;
  void setWidth(int pixels);
  int getHeight() const;
  void setHeight(int pixels);
  // Pixels across the brush, and how soft its edge is (0 hard, 1 all fall-off).
  float getBrushSize() const;
  void setBrushSize(float pixels);
  float getBrushSoftness() const;
  void setBrushSoftness(float softness);

  // The painting as a PNG, Base64: what is saved and what an edit sets.
  const std::string &getPicture() const;
  void setPicture(const std::string &picture);

  // What `picture` would be with a stroke through `points` (0 to 1 across and
  // down the picture) painted on, white or black. Changes nothing: the editor
  // sets what it answers, as one edit to undo.
  std::string paintedWith(const std::vector<PhVector2f> &points,
                          bool black) const;
  // All white, all black: as `picture` would be.
  std::string filled(bool white) const;
  void fillWhite();
  void fillBlack();

  // How white it is at (u, v), 0 to 1 across and down: what a zone asks.
  // Safe from any thread.
  float valueAt(const PhVector2f &uv) const;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }
  std::shared_ptr<const PhImage> acquireImage() const override;
};
