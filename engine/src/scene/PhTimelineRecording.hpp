#pragma once

#include "reflection/PhApi.hpp"

class PhObject;
class PhScene;
class PhTimelinePlayer;

// Puts what `player` recorded into the "timeline" of its component: as one step
// to undo, which stays when the scene stops and is as it was before it played.
PH_API void phKeepRecorded(PhObject &component, PhScene *scene,
                           PhTimelinePlayer &player);