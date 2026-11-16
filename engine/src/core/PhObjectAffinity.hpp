#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <string>

class PhObject;
class PhTypeInfo;

// Where an object may be touched. A scene object belongs to its scene's runtime
// thread; code that reaches one from any other thread -- a script run from the
// editor, a remote tool, a component script of another scene -- goes through
// phRunWhereOwned, which runs the work there and waits for it.
//
// Core only carries the question. The scene layer answers it (PhSceneServer
// installs the executor), so nothing here depends on scenes, and a script can
// walk from the engine to a subsystem to a scene without any C++ layer having
// to know the path.
//
// The executor is told whose the object is (its affinity, PhObject::
// getAffinity) and its id, never the object: it may be going on its own thread
// while this one asks. The id answers for an object whose affinity no one set.
using PhAffinityExecutor =
    std::function<bool(const void *affinity, const std::string &id,
                       const std::function<void()> &)>;

// Runs work on the thread that owns an object and answers true, or answers
// false when nothing owns it. `installer` is who answers; clearing takes the
// same key, so a second scene server going away does not take the first one's
// answer with it.
PH_API void phSetAffinityExecutor(const void *installer,
                                  PhAffinityExecutor executor);
PH_API void phClearAffinityExecutor(const void *installer);

// Runs `work` where `object` belongs and waits; what it throws is rethrown
// here. With no owner, or no executor installed, it runs on this thread.
PH_API void phRunWhereOwned(const PhObject *object,
                            const std::function<void()> &work);

// The same for an object held by reference, found without touching it. `work`
// may find it gone by the time it runs there, and asks the reference again.
PH_API void phRunWhereOwned(const PhRef<PhObject> &object,
                            const std::function<void()> &work);

// The same for an instance a binding holds as a pointer and its reflected
// type. A value that is not a PhObject belongs to whoever holds it.
PH_API void phRunWhereOwned(void *instance, const PhTypeInfo *type,
                            const std::function<void()> &work);
