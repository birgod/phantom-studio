#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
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
namespace PhIdRemap {
// What a node archive may have at its top: a list of {of, place, was}, the
// things that are named in it and are not in it, their ids being derived() of
// the id `of` and a place. They are given those that follow from the new one,
// and the list is gone after.
constexpr const char *kMadeIds = "madeIds";
// Returns what each id became.
PH_API std::unordered_map<std::string, std::string>
freshen(PhArchive &nodeArchive);
// The same, with ids that follow from the old ones and `seed`: made again, on
// another day or another machine, they are the same.
PH_API std::unordered_map<std::string, std::string>
derive(PhArchive &nodeArchive, std::string_view seed);
// Such an id for something that has none of its own to follow from.
PH_API std::string derived(std::string_view seed, std::string_view name);
} // namespace PhIdRemap
