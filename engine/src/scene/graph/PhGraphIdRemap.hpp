#pragma once

#include "PhApi.hpp"

class PhArchive;

// Regenerates every object id inside a serialized graph-node archive and
// repoints the internal port references (connection endpoints, group interface
// faces) to the new ids. This lets one prefab / group asset be instantiated
// many times without id collisions. External references (a node's targetId,
// resource refs, ...) are left untouched: they point outside the sub-graph.
namespace PhGraphIdRemap {
PH_API void freshen(PhArchive &nodeArchive);
}
