#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

// Every live PhObject by its id, kept by PhObject as instances come and go.
//
// It holds the cell a PhRef watches by, not the object, so an id and a
// reference are two ways to the same answer: where the object is and whose
// thread it is touched on (PhRef::affinity), read without touching it.
namespace PhObjectRegistry {

// A reference watching the live object with this id, null when there is none.
// Asked from any thread; what it finds is used on the thread that owns it.
//
// Two objects briefly share an id when one is rebuilt while the other is still
// held: the newer answers, and the older again once the newer is gone.
PH_API PhRef<PhObject> find(const std::string &id);

// How many times an object was given another id than it had: as long as that
// stays the same, those that are known by now are right.
PH_API uint64_t renames();
// The same of names, by which nodes are found under others.
PH_API uint64_t namings();

// Maintained by PhObject; not intended for general use.
// Under the id the cell has now.
void add(std::shared_ptr<const PhObjectCell> cell);
void remove(const PhObjectCell &cell);
void noteRename();
void noteNaming();

} // namespace PhObjectRegistry
