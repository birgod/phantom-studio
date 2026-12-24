#pragma once

#include "reflection/PhMetaKey.hpp"

namespace PhMeta {
// Type-level, on a codec: the higher is asked first.
inline constexpr PhMetaKey<int64_t> Priority{"priority"};
// Property-level, on a path beside PathFilter, which is then only the label
// ("Images"): the codec domain, by its interface ("ImageCodecInterface"), whose
// codecs' files the dialog shows, a plugin's included.
inline constexpr PhMetaKey<std::string> PathCodecs{"pathCodecs"};
} // namespace PhMeta
