#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <unordered_map>

class PhArchive;

// Regenerates every object id inside a serialized node archive and repoints the
// references that pointed at them. This lets one subtree (prefab, group, copy)
// be instantiated many times without id collisions.
//
// Ids are unique random tokens, so any string equal to one of the archive's own
// ids is a reference to it and is rewritten. References to objects outside the
// archive (resource refs, a node elsewhere in the scene) never match and are
// left untouched, which gives copies the expected semantics: links inside the
// copied set follow the copy, links leaving it keep pointing at the original
// target.
namespace PhSceneIdRemap {
// Returns what each id became.
PH_API std::unordered_map<std::string, std::string>
freshen(PhArchive &nodeArchive);
} // namespace PhSceneIdRemap
