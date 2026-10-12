#pragma once

#include "PhApi.hpp"

class PhObject;
class PhTransport;

// The playback an object in a scene offers: its own when it is a player (a
// component, a graph node that owns one), else that of the first component on
// it that is (a 2D or 3D node). Null when it has none. What a timeline clip and
// a Transport node name, so both find a player the same way.
PH_API PhTransport *phFindTransport(PhObject *object);
