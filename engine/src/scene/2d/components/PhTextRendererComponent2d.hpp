#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhFont.hpp"       // PhFontRenderMode
#include "PhTextLayout.hpp" // PhTextAlign
#include <memory>
#include <string>

class PhGpuCommandBuffer;

// Draws a text string into a 2D scene. Glyphs are rasterized via PhFont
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

  void setText(const std::string &text);
  const std::string &getText() const;

  void setFontAssetPath(const std::string &path);
  const std::string &getFontAssetPath() const;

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

  void setFont(std::shared_ptr<PhFont> font);
  std::shared_ptr<PhFont> getFont() const;

  // Newline-separated list of font asset paths, for the inspector picker.
  std::string availableFonts() const;

  void updateTextures() override;
  void render2d(PhGpuCommandBuffer &commandBuffer,
                const PhMatrix4f &orthoProjection) override;

  void onLoad() override;
  void onUnload() override;
  void onStop() override;

private:
  bool ensurePipeline();
  bool ensurePolyPipeline();
  void rebuild();
};
