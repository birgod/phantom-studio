#pragma once

#include "core/PhRef.hpp"
#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

class PhNode3d;

// Sharp at one distance and blurred before and behind it, as through a real
// lens: in every picture a camera of the scene takes, but not in the editor's
// own view, nor in a panorama.
class PH_API PhDepthOfFieldComponent3d : public PhPostEffect3d {
public:
  // What is sharp: this node wherever it goes, or without one the distance.
  void setFocusTarget(PhRef<PhNode3d> target);
  PhRef<PhNode3d> focusTarget() const { return _target; }
  void setFocusDistance(float metres);
  float focusDistance() const { return _settings.distance; }

  void setAperture(float fNumber);
  float aperture() const { return _settings.aperture; }
  void setSensorHeight(float millimetres);
  float sensorHeight() const { return _settings.sensorHeight; }
  void setMaxBlur(float share);
  float maxBlur() const { return _settings.maxBlur; }
  void setBokehAspect(float aspect);
  float bokehAspect() const { return _settings.bokehAspect; }
  // For a camera that looks through a measured lens.
  void setUseLens(bool use);
  bool useLens() const { return _settings.useLens; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhDepthOfFieldSettings _settings;
  PhRef<PhNode3d> _target;
};
