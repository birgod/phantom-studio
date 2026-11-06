#pragma once

#include "PhRustAbi.hpp"

class PhObject;
class PhVariant;

// Conversion across the script boundary.
//
// NOTE: this is the same conversion PhDotNetInterop performs, against the same
// reflection API, in the same direction -- the two differ only in the name of
// the struct. It belongs in engine/src/scripting/ as one implementation both
// plugins call. It has not been moved yet because doing so changes a working
// language backend, and that is worth its own change rather than riding along
// with a new one.

// Engine -> script. Strings are allocated here and freed with
// phFreeRustValue by whoever produced them.
PhRustValue phToRustValue(const PhVariant &value);

// Script -> engine.
PhVariant phFromRustValue(const PhRustValue &value);

// Frees what phToRustValue allocated.
void phFreeRustValue(const PhRustValue &value);

// The engine-backed host API, installed into every library that is loaded.
const PhRustHostApi *phRustHostApi();

// A boxed handle watching `object`, lent to a script object as it is made: it
// keeps a handle of its own to its host.
void *phRustWatch(PhObject *object);
void phRustReleaseWatch(void *watched);
