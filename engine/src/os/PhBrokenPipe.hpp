#pragma once

#include "reflection/PhApi.hpp"

// Writing to a pipe or a socket whose reader has gone raises SIGPIPE on Linux
// and macOS, which ends the process. From the first call on, for the whole
// process, the write fails instead. Call before such a write.
PH_API void phIgnoreBrokenPipes();
