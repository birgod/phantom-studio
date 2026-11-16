#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

/**
 * @brief Where the ears are
 *
 * Carries nothing but its node's transform. Sources ask for it and work out
 * what they sound like from there, which is why it has no properties: a
 * listener is a place, and the node already says where places are.
 *
 * One per scene, the first in document order. A second would have to mean two
 * people hearing two different things through one set of speakers, and there
 * is no way to render that.
 */
class PH_API PhAudioListenerComponent3d : public PhComponent3d {
public:
  PhAudioListenerComponent3d() = default;
};
