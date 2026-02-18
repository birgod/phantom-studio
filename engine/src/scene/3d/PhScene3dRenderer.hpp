#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhImage.hpp"
#include <memory>

class PhScene3d;

class PH_API PhScene3dRenderer {
public:
  PhScene3dRenderer();
  ~PhScene3dRenderer();

  PhScene3dRenderer(const PhScene3dRenderer &) = delete;
  PhScene3dRenderer &operator=(const PhScene3dRenderer &) = delete;

  // (Re)create the render target for the given size
  void setSize(int width, int height);

  int width() const;
  int height() const;
  bool isReady() const;

  // Clear color used at the start of each render pass
  void setClearColor(const PhColor &color);

  // Render scene and download pixels to CPU image
  // Returns true on success
  bool render(PhScene3d &scene);

  // RGBA8 image data after a successful render()
  const PhImage *image() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
