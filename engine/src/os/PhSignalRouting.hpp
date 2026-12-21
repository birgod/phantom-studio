#pragma once

#include "reflection/PhApi.hpp"

#include <functional>

// Signals in a process that holds several language runtimes.
//
// A runtime that turns a bad pointer into an exception does it in a signal
// handler, and a process has one handler per signal: each runtime takes over
// from the last and expects to come first. Go and CoreCLR cannot take turns
// that way -- one answering a fault raised on the other's stack ends the
// process -- and nor can two Go libraries, whose collector stops its threads
// with a signal the other one drops. So once a Go library is loaded the
// engine's handler is the one installed, and it hands each fault to whoever's
// code raised it.
//
// Every runtime that sets signal handlers starts inside one of these, whichever
// comes first. On Windows they only call what they are given: exceptions there
// find their own way.

// Runs `start`, which starts a runtime there is one of (CoreCLR).
PH_API void phStartRuntime(const std::function<void()> &start);

// Runs `load`, which maps a library with a runtime inside it (Go) and returns
// an address in it, or null when it did not map.
// ⚠️ The runtime has to be up when it returns: Go starts on a thread of its own,
// and is up once a call into the library has come back.
// ⚠️ The library stays mapped: the handlers this leaves in place run its code.
PH_API void phLoadRuntimeModule(const std::function<const void *()> &load);

// Before every call into a module, and before returning into one from a
// function of the engine's it called. ⚠️ Without it a nil pointer in Go destroys
// the heap on macOS, on a thread that has run managed code: CoreCLR has its
// threads' faults sent to it ahead of any signal, and answers by writing more
// onto the stack that faulted than a goroutine's has room for.
#ifdef __APPLE__
PH_API void phEnterRuntimeModule();
#else
inline void phEnterRuntimeModule() {}
#endif
