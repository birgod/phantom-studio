#pragma once

#include "codec/document/PhDocumentCodec.hpp"
#include "reflection/PhApi.hpp"

// Plain text and the formats that are text already (Markdown, CSV, JSON,
// YAML): as UTF-8, from UTF-16 with its mark or, failing UTF-8, Shift_JIS.
class PH_API PhTextDocumentCodec : public PhDocumentCodecInterface {
public:
  const char *name() const override { return "text"; }
  const std::vector<std::string> &extensions() const override;
  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;
  bool decode(const uint8_t *data, size_t size, PhDocumentText &out,
              std::string *error = nullptr) const override;
};

// HTML: the words of its body, headings as # lines, in the charset its meta
// names.
class PH_API PhHtmlDocumentCodec : public PhDocumentCodecInterface {
public:
  const char *name() const override { return "html"; }
  const std::vector<std::string> &extensions() const override;
  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;
  bool decode(const uint8_t *data, size_t size, PhDocumentText &out,
              std::string *error = nullptr) const override;
};
