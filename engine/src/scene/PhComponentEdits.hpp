#pragma once

#include "reflection/PhApi.hpp"

#include <string>

class PhScene;
class PhCommandServer;

// A component dragged onto another node of its scene: moved there, or a copy
// put there (`copy`). Run on the scene's own thread.

// Why it cannot go: no such component or node, a node of the other kind, a
// lock, a component the node already has one of (Unique / ExclusiveRoles), or
// one it needs that the node lacks. Empty when it can.
PH_API std::string phComponentDropRefusal(PhScene &scene,
                                          const std::string &componentId,
                                          const std::string &nodeId, bool copy);

// Does it, as one step to undo through `commands` (null applies directly).
// Returns the id of the component on the node it went to; empty when refused.
PH_API std::string phDropComponentOnNode(PhScene &scene,
                                         PhCommandServer *commands,
                                         const std::string &componentId,
                                         const std::string &nodeId, bool copy);
