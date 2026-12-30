#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "render/PhPostEffects.hpp"

#include <memory>
#include <string>
#include <unordered_map>

class PhGpuCommandBuffer;
class PhGpuTexture;

// The light that things in a picture throw on each other: a red wall on the
// floor before it, a screen on who stands by. Found from the picture before,
// whose light is what goes on from there, so that it goes from thing to thing
// as often as there are pictures. One of the steps of PhScreenReflections,
// which has what it goes by.
//
// It is of a few rays a pixel, laid over the pictures before: when the light
// changes it takes some of them to be all there.
class PhBouncedLight {
public:
  PhBouncedLight();
  ~PhBouncedLight();

  PhBouncedLight(const PhBouncedLight &) = delete;
  PhBouncedLight &operator=(const PhBouncedLight &) = delete;

  struct View {
    std::string name;
    double time = 0.0;
    double timeBefore = 0.0; // of `picture`
    PhMatrix4f viewProjection = PhMatrix4f::Identity();
    PhMatrix4f before = PhMatrix4f::Identity(); // through which `picture` was
    PhVector3f eye{0.0f, 0.0f, 0.0f};
    int width = 0;
    int height = 0;
    PhGpuTexture *seen = nullptr;    // which way things face (mirrored.hlsli)
    PhGpuTexture *metres = nullptr;  // how far away they are
    PhGpuTexture *picture = nullptr; // before, and in a how far that was
  };

  // For every pixel the light that comes to it, as a surface there takes it,
  // times how much of what is above it that comes from, which is in a. At least
  // as large as the view. Null when it could not. Outside of any pass. At one
  // time as often as wanted: each is laid over the step before.
  PhGpuTexture *render(PhGpuCommandBuffer &commands, const View &view,
                       const PhBouncedLightSettings &settings);

private:
  struct Kept;
  struct Impl;
  std::unique_ptr<Impl> _impl;
  std::unordered_map<std::string, Kept> _kept;
};
