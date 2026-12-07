#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <optional>
#include <string_view>

// How long to wait before trying again what the other end did not take for
// now: `first` before the first retry, doubled each time after, never more
// than `longest` (unless `first` itself is longer). `attempt` counts tries
// made so far, 1 for the first.
PH_API std::chrono::milliseconds phBackoff(std::chrono::milliseconds first,
                                           int attempt,
                                           std::chrono::milliseconds longest);

// An HTTP Retry-After value (RFC 9110 10.2.3): seconds ("120") or a date
// ("Sun, 06 Dec 2026 19:04:21 GMT", from now). nullopt when it says neither;
// a date passed already is 0.
PH_API std::optional<std::chrono::milliseconds>
phRetryAfter(std::string_view value);
