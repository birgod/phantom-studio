#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhFontResource.hpp" // PhFontRenderMode
#include "PhRef.hpp"
#include "PhTextLayout.hpp" // PhTextAlign
#include <memory>
#include <string>

class PhGpuCommandBuffer;

enum class PhTextSizeMode { Content, Fixed };

// Draws a text string into a 2D scene. Glyphs are rasterized via PhFontResource
// (raster / SDF / MSDF) into a packed atlas and drawn as textured quads laid
// out by PhTextLayout. All edits flow through reflection, so the scene archive
// and inspector need no text-specific code.
class PH_API PhTextRendererComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTextRendererComponent2d();
  ~PhTextRendererComponent2d() override;

  PhTextRendererComponent2d(const PhTextRendererComponent2d &) = delete;
  PhTextRendererComponent2d &
  operator=(const PhTextRendererComponent2d &) = delete;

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

  void setSizeMode(PhTextSizeMode mode);
  PhTextSizeMode getSizeMode() const;
  PhVector2f getContentSize() const;

  // PhSharedRef (not a bare shared_ptr) so reflection tags the property as a
  // resource reference (refType) for serialization and the inspector.
  void setFont(PhSharedRef<PhFontResource> font);
  PhSharedRef<PhFontResource> getFont() const;

  void updateTextures() override;
  void render2d(PhGpuCommandBuffer &commandBuffer,
                const PhMatrix4f &orthoProjection) override;

  void onLoad() override;
  void onUnload() override;
  void onStop() override;

private:
  bool ensurePipeline();
  bool ensurePolyPipeline();
  bool updateLayout();
  void updateContentSize();
  void syncNodeSize();
  void syncFontSizeToNode();
  void rebuild();
};
