#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

/**
 * @brief Where the ears are
 *
 * Sources ask for it and work out what they sound like from there: a listener
 * is a place, and the node already says where places are. All there is to say
 * of it besides is whether it has headphones on.
 *
 * One per scene, the first in document order. A second would have to mean two
 * people hearing two different things through one set of speakers, and there
 * is no way to render that.
 */
class PH_API PhAudioListenerComponent3d : public PhComponent3d {
public:
  PhAudioListenerComponent3d() = default;

  // Whether what it hears is for two ears, above and behind too, rather than
  // for the speakers of a room.
  bool headphones() const { return _headphones; }
  void setHeadphones(bool headphones);

private:
  bool _headphones = false;
};
