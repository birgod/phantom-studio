#pragma once

#include "reflection/PhApi.hpp"

#include <optional>
#include <string>
#include <string_view>

// Text in a named character set (a MIME charset: "ISO-2022-JP", "Shift_JIS",
// "windows-1252", "ks_c_5601-1987") as UTF-8, through the OS's converters
// (iconv; MultiByteToWideChar on Windows).
//
// Japanese is read the way Windows writes it: Shift_JIS as CP932 and
// ISO-2022-JP as CP50220, so circled digits and the like come through rather
// than failing the whole text.

// `bytes` in `charset` as UTF-8; what cannot be read becomes U+FFFD. nullopt
// when the charset is not one this machine converts.
PH_API std::optional<std::string> phToUtf8(std::string_view bytes,
                                           std::string_view charset);

// Valid UTF-8 as it is; a byte that is not part of a character becomes U+FFFD.
PH_API std::string phValidUtf8(std::string_view bytes);
PH_API bool phIsValidUtf8(std::string_view bytes);
