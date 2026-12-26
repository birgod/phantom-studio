#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

// Where a text that has no spaces between its words can be parted: a Japanese
// one by its phrases, a word and the particles after it, as it is read out and
// broken into lines. Which of its characters (phDecodeUtf8) a phrase begins
// with, other than the first after a space or a line end; those of a text that
// has only such are none.
//
// It is a guess, by the weights of BudouX. A ZERO WIDTH SPACE in the text parts
// it, as a space does, and a WORD JOINER keeps together what is on both sides
// of it. Neither changes what is told of the rest.
std::vector<uint32_t> PH_API phPhraseStarts(std::u32string_view text);

inline constexpr char32_t kPhZeroWidthSpace = U'\u200B';
inline constexpr char32_t kPhWordJoiner = U'\u2060';
