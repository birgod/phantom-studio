#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>

// UTF-8 text as its code points, for what counts characters or changes their
// case: a byte of a Japanese character is none.

// A byte that is not part of a character becomes U+FFFD.
PH_API std::u32string phCodePoints(std::string_view text);
PH_API std::string phFromCodePoints(std::u32string_view points);

// The other case of a letter of the Latin, Greek and Cyrillic alphabets, those
// of full width among them; anything else as it is. One letter for one: the
// German sharp s stays.
PH_API char32_t phUpperCase(char32_t point);
PH_API char32_t phLowerCase(char32_t point);
// Space of any kind, the ideographic among it.
PH_API bool phIsSpace(char32_t point);
// What is drawn on or about the character before it, of the marks of most
// scripts and of emoji, a joiner among them.
PH_API bool phIsMark(char32_t point);
