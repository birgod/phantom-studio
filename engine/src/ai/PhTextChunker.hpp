#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// How a document is cut for retrieval. Sizes count characters, not bytes: a
// Japanese text and an English one of one size say about as much.
struct PhChunkOptions {
  size_t size = 500;
  // What the start of a piece repeats of the end of the one before, so a
  // sentence cut in two is whole in one of them.
  size_t overlap = 50;
};

// Pieces of at most `size` characters, each cut at the largest boundary that
// fits: before a Markdown heading, then between paragraphs, lines, sentences
// (。. ! ?), clauses and words, and only last inside a word. Trimmed; none
// empty.
PH_API std::vector<std::string> phChunkText(std::string_view text,
                                            const PhChunkOptions &options = {});
