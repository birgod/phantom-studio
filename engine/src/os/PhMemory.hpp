#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

namespace PhMemory {

// How much of the machine's memory this program takes, as the system's own
// monitor would say; 0 when the system does not tell.
PH_API uint64_t usedByProcess();

} // namespace PhMemory
