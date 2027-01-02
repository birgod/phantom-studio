#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/PhSpriteSheetHost.hpp"

#include <memory>

class PhTextureResource;

/**
 * @brief A picture placed in a 2D scene
 *
 * As large as its texture's pixels over `pixelsPerUnit` (100 pixels is one
 * world unit), placed by its node with `pivot` (0..1 across the picture, from
 * the bottom-left) on the node's origin. Nothing is drawn until the texture
 * has a picture. One that is a sheet of pictures (PhSpriteSheetHost) shows one
 * of them, and is as large as that.
 */
class PH_API PhSpriteComponent2d : public PhSpriteSheetHost<PhComponent2d> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpriteComponent2d();
  ~PhSpriteComponent2d() override;

  void setTexture(PhRef<PhTextureResource> texture);
  PhRef<PhTextureResource> texture() const;
  PhColor color() const;
  void setColor(const PhColor &color);
  bool flipX() const;
  void setFlipX(bool flip);
  bool flipY() const;
  void setFlipY(bool flip);
  float pixelsPerUnit() const;
  void setPixelsPerUnit(float pixelsPerUnit);
  PhVector2f pivot() const;
  void setPivot(const PhVector2f &pivot);
  int sortingOrder() const override;
  void setSortingOrder(int order);

  // How large it is in world units (zero while there is no picture).
  PhVector2f size() const;
  // How many pixels its picture has, a sheet all of them (zero while there is
  // none).
  PhVector2i pictureSize() const;

  // Between the picture's pixels -- x right, y down, (0, 0) its top-left
  // corner, what a detector given the picture answers in -- and the node's
  // frame or the world, as it is drawn (flips included). Zero while there is
  // no picture.
  PhVector2f pixelToLocal(const PhVector2f &pixel) const;
  PhVector2f localToPixel(const PhVector2f &local) const;
  PhVector2f pixelToWorld(const PhVector2f &pixel) const;
  PhVector2f worldToPixel(const PhVector2f &world) const;

  void draw2d(const PhDraw2dContext &context) override;
  std::optional<PhRectf> localBounds() const override;
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  // The scene keeps its picture current, once for all that show it
  // (PhDrawList2d::pictured).
  bool isAtRest(Pass pass) const override;
};
