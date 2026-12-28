#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <functional>

// Calls `each` with 0 to count - 1, several at once: on this thread, and on as
// many more as are free. For parts that take milliseconds each -- the pictures
// of a model. What all callers take together stays within half the processor's
// threads, so that several models read at once do not start one for every
// picture; with none free it all happens here. Returns when all are done, and
// throws the first thing one threw.
PH_API void phSideBySide(size_t count, const std::function<void(size_t)> &each);
