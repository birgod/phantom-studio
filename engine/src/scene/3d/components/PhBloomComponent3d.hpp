#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

class PhTextureResource;

// Light spilling out of what is brighter than white: a lamp, a highlight, a
// material that emits. And what else a lens makes of it: flares, rays, dust
// that lights up.
class PH_API PhBloomComponent3d : public PhPostEffect3d {
public:
  // Out of line, where the texture's type is complete.
  PhBloomComponent3d();
  ~PhBloomComponent3d() override;

  void setIntensity(float intensity);
  float intensity() const { return _settings.intensity; }
  void setThreshold(float threshold);
  float threshold() const { return _settings.threshold; }
  void setSoftKnee(float softKnee);
  float softKnee() const { return _settings.softKnee; }
  void setRadius(float radius);
  float radius() const { return _settings.radius; }
  void setTint(const PhColor &tint);
  PhColor tint() const { return _settings.tint; }

  void setFlare(float v);
  float flare() const { return _settings.flare; }
  void setFlareGhosts(int v);
  int flareGhosts() const { return _settings.flareGhosts; }
  void setFlareSpacing(float v);
  float flareSpacing() const { return _settings.flareSpacing; }
  void setFlareHalo(float v);
  float flareHalo() const { return _settings.flareHalo; }
  void setStreaks(float v);
  float streaks() const { return _settings.streaks; }
  void setStreakCount(int v);
  int streakCount() const { return _settings.streakCount; }
  void setStreakAngle(float v);
  float streakAngle() const { return _settings.streakAngle; }
  void setStreakLength(float v);
  float streakLength() const { return _settings.streakLength; }
  // A picture of what is on the lens, over the whole picture.
  void setDirt(PhRef<PhTextureResource> texture);
  PhRef<PhTextureResource> dirt() const;
  void setDirtStrength(float v);
  float dirtStrength() const { return _settings.dirtStrength; }

  void addTo(PhPostEffects &effects) const override;

private:
  template <typename T>
  void set(T PhBloomSettings::*part, T value, const char *property) {
    if (_settings.*part == value)
      return;
    _settings.*part = value;
    notifyPropertyChanged(property);
  }

  PhBloomSettings _settings;
  PhRef<PhTextureResource> _dirt;
};
