#pragma once

#include "calibration/PhLensTable.hpp"
#include "core/PhRef.hpp"
#include "math/PhProjection3d.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>

class PhLensResource;

// What a camera or a projector sees through a Lens asset at its own zoom, focus
// and iris. What was typed into the component (its field of view, its lens
// shift) stays as it was, unread while there is a lens, so taking the lens away
// gives it back, and turning a ring does not rewrite the scene file with what
// it implies.
//
// Used from the thread that owns the component.
class PH_API PhLensedOptics {
public:
  PhRef<PhLensResource> getLens() const { return _lens; }
  void setLens(PhRef<PhLensResource> lens);
  // An orthographic component has no lens to look through.
  bool hasLens() const;

  float getZoom() const { return _zoom; }
  void setZoom(float zoom) { _zoom = zoom; }
  float getFocus() const { return _focus; }
  void setFocus(float focus) { _focus = focus; }
  float getIris() const { return _iris; }
  void setIris(float iris) { _iris = iris; }

  // Rings something is moving (a tracked lens), read in place of the ones above
  // and never saved: following an encoder does not edit the scene.
  void setLiveRings(float zoom, float focus, const std::optional<float> &iris);
  void clearLiveRings() { _live = false; }
  // The rings looked through: the live ones while something moves them.
  float zoomInEffect() const { return _live ? _liveZoom : _zoom; }
  float focusInEffect() const { return _live ? _liveFocus : _focus; }
  float irisInEffect() const { return _live && _liveIris ? *_liveIris : _iris; }

  // The lens now. Invalid intrinsics when it has nothing measured.
  const PhLensState &state() const;

  // `typed` with no lens to speak of; otherwise the lens's, for a picture of
  // this size, between the same clip planes.
  const PhProjection3d &projection(const PhProjection3d &typed,
                                   const PhVector2i &resolution) const;

private:
  PhRef<PhLensResource> _lens;
  float _zoom = 0.0f;
  float _focus = 0.0f;
  float _iris = 0.0f;
  bool _live = false;
  float _liveZoom = 0.0f;
  float _liveFocus = 0.0f;
  std::optional<float> _liveIris;

  // Read once per position: a frame asks many times, and it is a table.
  mutable PhLensState _state;
  mutable uint64_t _stateVersion = 0;
  mutable const PhLensResource *_stateLens = nullptr;
  mutable float _stateZoom = -1.0f;
  mutable float _stateFocus = -1.0f;
  mutable float _stateIris = -1.0f;
  mutable PhProjection3d _projection;
};
