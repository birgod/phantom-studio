#pragma once

#include "math/PhAABB.hpp"
#include "reflection/PhApi.hpp"

struct Ph3dDecodeResult;

// How far a decoded model reaches, in model space: every primitive where the
// nodes that draw it put it, a skinned one as its joints bend it at rest.
// Not valid for a model with nothing to draw.
PH_API PhAABB ph3dBounds(const Ph3dDecodeResult &result);
