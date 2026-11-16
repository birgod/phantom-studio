#include "scene/3d/PhLensedOptics.hpp"

#include "resource/calibration/PhLensResource.hpp"

void PhLensedOptics::setLens(PhRef<PhLensResource> lens) {
  _lens = std::move(lens);
  _state = {};
  _stateLens = nullptr;
}

void PhLensedOptics::setLiveRings(float zoom, float focus,
                                  const std::optional<float> &iris) {
  _live = true;
  _liveZoom = zoom;
  _liveFocus = focus;
  _liveIris = iris;
}

const PhLensState &PhLensedOptics::state() const {
  const PhLensResource *lens = _lens.get();
  if (!lens)
    return _state;
  const uint64_t version = lens->getVersion();
  const float zoom = _live ? _liveZoom : _zoom;
  const float focus = _live ? _liveFocus : _focus;
  const float iris = _live ? _liveIris.value_or(_iris) : _iris;
  if (lens != _stateLens || version != _stateVersion || zoom != _stateZoom ||
      focus != _stateFocus || iris != _stateIris) {
    _state = lens->evaluate(zoom, focus, iris);
    _stateLens = lens;
    _stateVersion = version;
    _stateZoom = zoom;
    _stateFocus = focus;
    _stateIris = iris;
  }
  return _state;
}

bool PhLensedOptics::hasLens() const { return state().intrinsics.isValid(); }

const PhProjection3d &
PhLensedOptics::projection(const PhProjection3d &typed,
                           const PhVector2i &resolution) const {
  if (typed.getType() != PhProjection3d::Type::Perspective || !hasLens())
    return typed;
  _projection.setIntrinsics(
      state().intrinsics.filling(resolution.x(), resolution.y()),
      typed.getNearPlane(), typed.getFarPlane());
  return _projection;
}
