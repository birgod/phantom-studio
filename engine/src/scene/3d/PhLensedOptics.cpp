#include "PhLensedOptics.hpp"
#include "PhLensResource.hpp"

void PhLensedOptics::setLens(PhSharedRef<PhLensResource> lens) {
  _lens = std::move(lens);
  _state = {};
  _stateLens = nullptr;
}

const PhLensState &PhLensedOptics::state() const {
  const PhLensResource *lens = _lens.get();
  if (!lens)
    return _state;
  const uint64_t version = lens->getVersion();
  if (lens != _stateLens || version != _stateVersion || _zoom != _stateZoom ||
      _focus != _stateFocus || _iris != _stateIris) {
    _state = lens->evaluate(_zoom, _focus, _iris);
    _stateLens = lens;
    _stateVersion = version;
    _stateZoom = _zoom;
    _stateFocus = _focus;
    _stateIris = _iris;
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
