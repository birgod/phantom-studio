#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhFontResource.hpp" // PhFontRenderMode
#include "PhMaterialProvider2d.hpp"
#include "PhRef.hpp"
#include "PhShapeProvider2d.hpp"
#include "PhTextLayout.hpp" // PhTextAlign
#include "PhTextureProvider2d.hpp"
#include <memory>
#include <string>

class PhShape2d;
class PhMaterial2d;
class PhTextureResource;

// Draws a text string in a 2D scene via the source/renderer split: contributes
// the glyph geometry (shape), the glyph atlas (texture, non-polygon modes) and
// the text material (shader) to the node's PhRendererComponent2d. Glyphs are
// laid out by PhTextLayout and normalized to the node's [0,1] frame so text
// composes with warp / mask. Always content-sized (node.size tracks the text).
class PH_API PhTextComponent2d : public PhComponent2d,
                                         public PhShapeProvider2d,
                                         public PhTextureProvider2d,
                                         public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTextComponent2d();
  ~PhTextComponent2d() override;

  PhTextComponent2d(const PhTextComponent2d &) = delete;
  PhTextComponent2d &
  operator=(const PhTextComponent2d &) = delete;

  void setNode(PhNode2d *node) override;

  void setText(const std::string &text);
  const std::string &getText() const;

  void setFontSize(int pixelSize);
  int getFontSize() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  void setRenderMode(PhFontRenderMode mode);
  PhFontRenderMode getRenderMode() const;

  void setAlign(PhTextAlign align);
  PhTextAlign getAlign() const;

  void setLineSpacing(float spacing);
  float getLineSpacing() const;

  PhVector2f getContentSize() const;

  // PhSharedRef (not a bare shared_ptr) so reflection tags the property as a
  // resource reference (refType) for serialization and the inspector.
  void setFont(PhSharedRef<PhFontResource> font);
  PhSharedRef<PhFontResource> getFont() const;

  // PhShapeProvider2d / PhTextureProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  PhTextureResource *texture() const override; // atlas (null in polygon mode)
  PhMaterial2d *material() const override;

  void updateTextures() override;
  void onLoad() override;
  void onUnload() override;

private:
  bool updateLayout();
  void updateContentSize();
  void syncNodeSize();
  void rebuild();
};
