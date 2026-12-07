#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Standard Base64 (RFC 4648). Self-contained so core stays free of
// crypto-library dependencies.
PH_API std::string phBase64Encode(const uint8_t *data, size_t size);
PH_API std::string phBase64Encode(std::string_view bytes);
// The bytes, in a string. Whitespace is skipped; nullopt for anything else
// that is not Base64.
PH_API std::optional<std::string> phBase64Decode(std::string_view text);
