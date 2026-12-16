#include "ai/PhTextChunker.hpp"

#include "core/PhString.hpp"

#include <array>
#include <deque>

namespace {

size_t characters(std::string_view text) {
  size_t count = 0;
  for (const char c : text)
    count += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  return count;
}

// From the coarsest boundary to the finest. A heading starts the piece after
// it; every other boundary ends the piece before it.
struct Boundary {
  std::string_view text;
  bool startsNext = false;
};
constexpr std::array kBoundaries = {
    Boundary{"\n#", true}, Boundary{"\n\n"}, Boundary{"\n"}, Boundary{"。"},
    Boundary{"．"},        Boundary{"！"},   Boundary{"？"}, Boundary{". "},
    Boundary{"! "},        Boundary{"? "},   Boundary{"；"}, Boundary{"; "},
    Boundary{"、"},        Boundary{"，"},   Boundary{", "}, Boundary{" "}};

// Cut at every `boundary`, which each piece keeps.
std::vector<std::string_view> cutAt(std::string_view text,
                                    const Boundary &boundary) {
  std::vector<std::string_view> pieces;
  size_t begin = 0;
  size_t at = 0;
  while ((at = text.find(boundary.text, at)) != std::string_view::npos) {
    const size_t end = boundary.startsNext ? at + 1 : at + boundary.text.size();
    if (end > begin)
      pieces.push_back(text.substr(begin, end - begin));
    begin = end;
    at += boundary.text.size();
  }
  if (begin < text.size())
    pieces.push_back(text.substr(begin));
  return pieces;
}

// Within a word: at most `size` characters each.
void cutCharacters(std::string_view text, size_t size,
                   std::vector<std::string_view> &out) {
  size_t begin = 0;
  size_t count = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
      continue;
    if (count == size) {
      out.push_back(text.substr(begin, i - begin));
      begin = i;
      count = 0;
    }
    ++count;
  }
  if (begin < text.size())
    out.push_back(text.substr(begin));
}

// Pieces of at most `size` characters, the finest boundaries only where the
// coarser ones leave a piece too long.
void split(std::string_view text, size_t size, size_t level,
           std::vector<std::string_view> &out) {
  if (characters(text) <= size) {
    out.push_back(text);
    return;
  }
  for (; level < kBoundaries.size(); ++level) {
    if (text.find(kBoundaries[level].text) == std::string_view::npos)
      continue;
    for (const auto piece : cutAt(text, kBoundaries[level]))
      split(piece, size, level + 1, out);
    return;
  }
  cutCharacters(text, size, out);
}

} // namespace

std::vector<std::string> phChunkText(std::string_view text,
                                     const PhChunkOptions &options) {
  const size_t size = std::max<size_t>(options.size, 1);
  const size_t overlap = std::min(options.overlap, size / 2);
  std::vector<std::string_view> pieces;
  split(text, size, 0, pieces);

  // Pieces put back together while they fit, each chunk starting with the
  // last pieces of the one before that fit in `overlap`.
  std::vector<std::string> chunks;
  std::deque<std::string_view> current;
  size_t total = 0;
  const auto emit = [&] {
    std::string chunk;
    for (const auto piece : current)
      chunk += piece;
    const std::string_view trimmed = PhString::trim(chunk);
    if (!trimmed.empty() && (chunks.empty() || chunks.back() != trimmed))
      chunks.emplace_back(trimmed);
  };
  for (const auto piece : pieces) {
    const size_t length = characters(piece);
    if (total + length > size && !current.empty()) {
      emit();
      while (!current.empty() && (total > overlap || total + length > size)) {
        total -= characters(current.front());
        current.pop_front();
      }
    }
    current.push_back(piece);
    total += length;
  }
  if (!current.empty())
    emit();
  return chunks;
}
