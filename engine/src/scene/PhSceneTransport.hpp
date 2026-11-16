#pragma once

#include "reflection/PhApi.hpp"

#include <string>

class PhObject;
class PhScene;
class PhTransport;

// The playback an object in a scene offers: its own when it is a player (a
// component, a graph node that owns one), else that of the first component on
// it that is (a 2D or 3D node). Null when it has none. What a timeline clip and
// a Transport node name, so both find a player the same way.
PH_API PhTransport *phFindTransport(PhObject *object);

// What a clip or a Transport node names by id: an object in `scene`, else a
// resource (a media texture on a material), which belongs to no scene.
PH_API PhTransport *phFindTransport(PhScene *scene, const std::string &id);
