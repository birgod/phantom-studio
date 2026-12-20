#pragma once

#include "reflection/PhMetaKey.hpp"

namespace PhMeta {
// Type-level, on a codec: the higher is asked first.
inline constexpr PhMetaKey<int64_t> Priority{"priority"};
} // namespace PhMeta
