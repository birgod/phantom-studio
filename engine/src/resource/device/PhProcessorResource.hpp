#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

// A sensor source that reads other sources and publishes what it made of them:
// a body tracker from a camera, matting from a picture, objects from scans.
// Nothing outside the engine is opened; it is processing kept as an asset so
// several places can read the one result. A graph node does the same work on
// one picture handed to it; this is for a stream that keeps coming. What
// processors share (choosing their inputs again, their models) belongs here.
class PH_API PhProcessorResource : public PhSensorSourceResource {};
