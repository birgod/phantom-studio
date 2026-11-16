#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string>
#include <vector>

// Text to speech a sentence at a time: the first is heard while the rest are
// still being made, and none is longer than a service takes at once.
//
// A sentence ends at 。！？!? and a line break, at a full stop followed by a
// space (not "3.14", not "e.g." mid-word), and takes the closing brackets
// and quotes that follow it. Nothing inside 「」『』（）“” ends one but a line
// break: a line of dialogue is said in one breath. One longer than
// `maxBytes` is cut at
// its last comma or space before that, or else where it must (never inside
// a UTF-8 character).
PH_API std::vector<std::string> phSplitSpeech(const std::string &text,
                                              size_t maxBytes = 600);
