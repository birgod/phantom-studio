#pragma once

#include "reflection/PhApi.hpp"

#include <functional>

class PhGraphNode;

// Has the graph `node` is in publish its directory again, from any thread:
// for a dropdown whose choices were asked for off the graph thread and have
// now come in.
PH_API std::function<void()> phGraphRepublisher(const PhGraphNode &node);
