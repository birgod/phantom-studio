#pragma once

#include "core/PhColor.hpp"
#include "render/PhFog.hpp"
#include "scene/3d/PhComponent3d.hpp"

// The air of the scene (PhFogSettings), in every view of it. One per scene, as
// with the environment: the first in document order. Of its node only the
// height counts, which the fog's own is above.
class PH_API PhFogComponent3d : public PhComponent3d {
public:
  float density() const { return _settings.density; }
  void setDensity(float density);
  float height() const { return _settings.height; }
  void setHeight(float height);
  float falloff() const { return _settings.falloff; }
  void setFalloff(float falloff);
  float startDistance() const { return _settings.start; }
  void setStartDistance(float metres);
  float endDistance() const { return _settings.end; }
  void setEndDistance(float metres);
  float maxOpacity() const { return _settings.most; }
  void setMaxOpacity(float opacity);
  PhColor color() const { return _settings.color; }
  void setColor(const PhColor &color);
  float brightness() const { return _settings.brightness; }
  void setBrightness(float brightness);
  float environment() const { return _settings.environment; }
  void setEnvironment(float amount);
  float sky() const { return _settings.sky; }
  void setSky(float amount);
  float shafts() const { return _settings.shafts; }
  void setShafts(float amount);
  float shaftFocus() const { return _settings.shaftFocus; }
  void setShaftFocus(float focus);
  float shaftDistance() const { return _settings.shaftDistance; }
  void setShaftDistance(float metres);

  // With its height in the world.
  PhFogSettings settings() const;

private:
  void set(float &held, float value, float least, float most, const char *name);

  PhFogSettings _settings;
};
