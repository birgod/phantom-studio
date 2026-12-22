#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

struct PhPostEffects;

// Something done to the scene's picture after it is drawn: every view of the
// scene -- the viewport, a camera's texture, a panorama -- gets it.
//
// One of a kind per scene, as with the environment: the first in document order
// wins, and the node's transform means nothing. Where in the chain it goes is
// not a setting (see PhPostEffects).
class PH_API PhPostEffect3d : public PhComponent3d {
public:
  // Say what this one asks for, unless its kind is in `effects` already.
  virtual void addTo(PhPostEffects &effects) const = 0;
};
