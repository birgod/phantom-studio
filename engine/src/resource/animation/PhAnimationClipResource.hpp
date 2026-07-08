#pragma once

#include "PhAnimationClip.hpp"
#include "PhApi.hpp"
#include "PhResource.hpp"
#include <string>

// Asset wrapper for a reusable animation clip. Holds a PhAnimationClip (the
// pure concept) and gives it residency + asset identity so multiple players can
// share and retarget it. Authored clips are stored as reflected instance data
// (.res); external formats (glTF, ...) are imported later via loadSource.
class PH_API PhAnimationClipResource : public PhResource {
public:
  PhAnimationClipResource() = default;

  const PhAnimationClip &clip() const { return _clip; }
  PhAnimationClip &clip() { return _clip; }
  PhAnimationClip getClip() const { return _clip; }
  void setClip(PhAnimationClip clip);

  double duration() const { return _clip.effectiveDuration(); }
  bool loop() const { return _clip.loop(); }

  bool loadSource(const std::string &path) override;

private:
  PhAnimationClip _clip;
};
