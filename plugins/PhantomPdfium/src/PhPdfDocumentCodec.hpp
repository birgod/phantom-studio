#pragma once

#include <codec/document/PhDocumentCodec.hpp>

// PDF through PDFium: the text of each page, pages apart by an empty line,
// and the document's Title. A scanned page has no text to give (it is a
// picture): it comes out empty.
class PhPdfDocumentCodec : public PhDocumentCodecInterface {
public:
  const char *name() const override { return "pdf"; }
  const std::vector<std::string> &extensions() const override;
  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;
  bool decode(const uint8_t *data, size_t size, PhDocumentText &out,
              std::string *error = nullptr) const override;
};

// PDFium is one library state for the process, used by one thread at a time.
void phPdfiumInitialize();
void phPdfiumFinalize();
