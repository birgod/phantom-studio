#pragma once

#include <reflection/PhApi.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// What a document says, for a knowledge base to cut into pieces and embed.
struct PhDocumentText {
  // Its own title (an HTML <title>, a PDF's Title, a Markdown file's first
  // heading); empty when it has none.
  std::string title;
  // UTF-8, blocks apart by an empty line, sections as Markdown's # lines
  // where the format has them.
  std::string text;
};

// Reads a kind of document as text: plain text and Markdown, HTML, and what
// plugins add (PDF). Discovered like every codec (PhCodecRegistry).
class PH_API PhDocumentCodecInterface {
public:
  virtual ~PhDocumentCodecInterface() = default;

  virtual const char *name() const = 0;
  // Lowercase extensions without the dot.
  virtual const std::vector<std::string> &extensions() const = 0;

  // header: up to 16 leading bytes (nullable), ext: lowercase extension
  // without dot (nullable).
  virtual bool canDecode(const uint8_t *header, size_t headerSize,
                         const char *ext) const = 0;

  // False with the reason in `error`.
  virtual bool decode(const uint8_t *data, size_t size, PhDocumentText &out,
                      std::string *error = nullptr) const = 0;
};
