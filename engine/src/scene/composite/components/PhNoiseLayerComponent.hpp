#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"

#include <memory>

class PhMaterial2d;

// What the noise is made of.
//   White     one random value per cell, no correlation -- static, grain
//   Value     random values blended between cells -- soft blotches
//   Perlin    gradient noise -- clouds, smoke, caustics
//   Cellular  distance to the nearest scattered point -- cells, stone, water
enum class PhNoiseType { White, Value, Perlin, Cellular };

/**
 * @brief A layer of procedural noise, generated on the GPU
 *
 * Each pixel maps the noise value between `lowColor` and `highColor`, so the
 * same layer is grain over a picture (Additive or Multiply), a texture of its
 * own, or a test pattern that shows every pixel of an output is alive.
 *
 * **`scale` is the size of one cell in the node's own units**, not a count
 * across it. Resizing the node shows more noise rather than stretching it, and
 * the cells stay square whatever the node's shape.
 *
 * `speed` evolves it in cells per second of wall time, the way a movie plays: a
 * stopped editor still moves, and an output running headless does too. At zero
 * nothing is redrawn.
 */
class PH_API PhNoiseLayerComponent : public PhLayerComponent,
                                     public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNoiseLayerComponent();
  ~PhNoiseLayerComponent() override;

  PhNoiseLayerComponent(const PhNoiseLayerComponent &) = delete;
  PhNoiseLayerComponent &operator=(const PhNoiseLayerComponent &) = delete;

  PhNoiseType getType() const;
  void setType(PhNoiseType type);

  float getScale() const;
  void setScale(float scale);

  // Layers of finer noise added on top, each twice the frequency of the last
  // and `roughness` times its amplitude. White noise has no finer layer.
  int getOctaves() const;
  void setOctaves(int octaves);
  float getRoughness() const;
  void setRoughness(float roughness);

  float getSpeed() const;
  void setSpeed(float speed);

  int getSeed() const;
  void setSeed(int seed);

  PhColor getLowColor() const;
  void setLowColor(const PhColor &color);
  PhColor getHighColor() const;
  void setHighColor(const PhColor &color);

  bool hasLiveContent() const override;
  void onUpdateContent() override;

  // PhMaterialProvider2d.
  PhMaterial2d *material() const override;
};
