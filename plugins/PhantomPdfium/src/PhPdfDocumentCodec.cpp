#include "PhPdfDocumentCodec.hpp"

#include <reflection/PhReflection.hpp>

#include <cstring>
#include <format>
#include <mutex>

#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <fpdfview.h>

namespace {

// PDFium keeps one state for the process and is not safe across threads.
std::mutex &pdfium() {
  static std::mutex mutex;
  return mutex;
}
bool initialized = false;

void appendUtf8(std::string &out, uint32_t code) {
  if (code < 0x80) {
    out.push_back(static_cast<char>(code));
  } else if (code < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (code >> 6)));
    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
  } else if (code < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (code >> 12)));
    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (code >> 18)));
    out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
  }
}

// PDFium's UTF-16LE as UTF-8, \r\n as \n.
std::string utf8Of(const unsigned short *text, size_t length) {
  std::string out;
  out.reserve(length);
  for (size_t i = 0; i < length; ++i) {
    uint32_t code = text[i];
    if (code == 0)
      break;
    if (code >= 0xD800 && code < 0xDC00 && i + 1 < length &&
        text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000) {
      code = 0x10000 + ((code - 0xD800) << 10) + (text[i + 1] - 0xDC00);
      ++i;
    } else if (code >= 0xD800 && code < 0xE000) {
      code = 0xFFFD;
    }
    if (code == '\r')
      continue;
    appendUtf8(out, code);
  }
  return out;
}

std::string titleOf(FPDF_DOCUMENT document) {
  const unsigned long bytes = FPDF_GetMetaText(document, "Title", nullptr, 0);
  if (bytes <= 2)
    return {};
  std::vector<unsigned short> text(bytes / 2);
  FPDF_GetMetaText(document, "Title", text.data(), bytes);
  return utf8Of(text.data(), text.size());
}

std::string pageText(FPDF_DOCUMENT document, int index) {
  FPDF_PAGE page = FPDF_LoadPage(document, index);
  if (!page)
    return {};
  std::string text;
  if (FPDF_TEXTPAGE textPage = FPDFText_LoadPage(page)) {
    const int count = FPDFText_CountChars(textPage);
    if (count > 0) {
      std::vector<unsigned short> buffer(static_cast<size_t>(count) + 1);
      const int written = FPDFText_GetText(textPage, 0, count, buffer.data());
      if (written > 0)
        text = utf8Of(buffer.data(), static_cast<size_t>(written));
    }
    FPDFText_ClosePage(textPage);
  }
  FPDF_ClosePage(page);
  return text;
}

std::string why(unsigned long error) {
  switch (error) {
  case FPDF_ERR_FORMAT:
    return "not a PDF, or a damaged one";
  case FPDF_ERR_PASSWORD:
    return "it needs a password";
  case FPDF_ERR_SECURITY:
    return "its security handler is not supported";
  default:
    return std::format("PDFium could not open it (error {})", error);
  }
}

} // namespace

void phPdfiumInitialize() {
  std::lock_guard lock(pdfium());
  if (initialized)
    return;
  FPDF_LIBRARY_CONFIG config{};
  config.version = 2;
  FPDF_InitLibraryWithConfig(&config);
  initialized = true;
}

void phPdfiumFinalize() {
  std::lock_guard lock(pdfium());
  if (!initialized)
    return;
  FPDF_DestroyLibrary();
  initialized = false;
}

const std::vector<std::string> &PhPdfDocumentCodec::extensions() const {
  static const std::vector<std::string> kExtensions = {"pdf"};
  return kExtensions;
}

bool PhPdfDocumentCodec::canDecode(const uint8_t *header, size_t headerSize,
                                   const char *ext) const {
  if (header && headerSize >= 5 && std::memcmp(header, "%PDF-", 5) == 0)
    return true;
  return ext && std::strcmp(ext, "pdf") == 0;
}

bool PhPdfDocumentCodec::decode(const uint8_t *data, size_t size,
                                PhDocumentText &out, std::string *error) const {
  std::lock_guard lock(pdfium());
  if (!initialized) {
    if (error)
      *error = "the PDFium plugin is not running";
    return false;
  }
  FPDF_DOCUMENT document =
      FPDF_LoadMemDocument64(data, size, /*password=*/nullptr);
  if (!document) {
    if (error)
      *error = why(FPDF_GetLastError());
    return false;
  }
  out.title = titleOf(document);
  out.text.clear();
  const int pages = FPDF_GetPageCount(document);
  for (int i = 0; i < pages; ++i) {
    std::string text = pageText(document, i);
    while (!text.empty() && (text.back() == '\n' || text.back() == ' '))
      text.pop_back();
    if (text.empty())
      continue;
    if (!out.text.empty())
      out.text += "\n\n";
    out.text += text;
  }
  FPDF_CloseDocument(document);
  return true;
}

PH_REGISTRATION {
  PhType<PhPdfDocumentCodec>("PdfDocumentCodec")
      .module("Pdfium")
      .constructor<>()
      .base_class<PhDocumentCodecInterface>();
}
