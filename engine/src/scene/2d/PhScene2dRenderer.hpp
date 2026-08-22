#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhImage.hpp"
#include <memory>

class PhScene2d;

class PH_API PhScene2dRenderer {
public:
  PhScene2dRenderer();
  ~PhScene2dRenderer();

  PhScene2dRenderer(const PhScene2dRenderer &) = delete;
  PhScene2dRenderer &operator=(const PhScene2dRenderer &) = delete;

  // Render target is viewport-resolution (not canvas-resolution).
  void setSize(int width, int height);
  int width() const;
  int height() const;
  bool isReady() const;

  void setClearColor(const PhColor &color);
  void setPipelinedReadback(bool on);
  bool render(PhScene2d &scene);
  const PhImage *image() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
