#include "PhPdfDocumentCodec.hpp"

#include "codec/PhCodecs.hpp"

#include <format>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A PDF of one page per text, in Helvetica, with its offsets worked out.
std::string pdfOf(const std::vector<std::string> &pages,
                  const std::string &title) {
  std::vector<std::string> objects;
  objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
  std::string kids;
  for (size_t i = 0; i < pages.size(); ++i)
    kids += std::format("{} 0 R ", 4 + 2 * i);
  objects.push_back(std::format("<< /Type /Pages /Kids [{}] /Count {} >>", kids,
                                pages.size()));
  objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
  for (size_t i = 0; i < pages.size(); ++i) {
    objects.push_back(std::format(
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Resources << "
        "/Font << /F1 3 0 R >> >> /Contents {} 0 R >>",
        5 + 2 * i));
    const std::string stream =
        std::format("BT /F1 12 Tf 20 100 Td ({}) Tj ET", pages[i]);
    objects.push_back(std::format("<< /Length {} >>\nstream\n{}\nendstream",
                                  stream.size(), stream));
  }
  objects.push_back(std::format("<< /Title ({}) >>", title));

  std::string pdf = "%PDF-1.4\n";
  std::vector<size_t> offsets;
  for (size_t i = 0; i < objects.size(); ++i) {
    offsets.push_back(pdf.size());
    pdf += std::format("{} 0 obj\n{}\nendobj\n", i + 1, objects[i]);
  }
  const size_t xref = pdf.size();
  pdf += std::format("xref\n0 {}\n0000000000 65535 f \n", objects.size() + 1);
  for (const size_t offset : offsets)
    pdf += std::format("{:010} 00000 n \n", offset);
  pdf += std::format("trailer\n<< /Size {} /Root 1 0 R /Info {} 0 R >>\n"
                     "startxref\n{}\n%%EOF\n",
                     objects.size() + 1, objects.size(), xref);
  return pdf;
}

class PhPdfDocumentCodecTest : public ::testing::Test {
protected:
  void SetUp() override { phPdfiumInitialize(); }
  void TearDown() override { phPdfiumFinalize(); }
};

TEST_F(PhPdfDocumentCodecTest, ReadsTheTextOfEachPageAndTheTitle) {
  const std::string pdf =
      pdfOf({"The robot charges at night.", "It sleeps by day."}, "Manual");
  PhPdfDocumentCodec codec;
  PhDocumentText document;
  std::string error;
  ASSERT_TRUE(codec.decode(reinterpret_cast<const uint8_t *>(pdf.data()),
                           pdf.size(), document, &error))
      << error;
  EXPECT_EQ(document.title, "Manual");
  EXPECT_EQ(document.text, "The robot charges at night.\n\nIt sleeps by day.");
}

// What a knowledge base does: the codec is found by the file's first bytes.
TEST_F(PhPdfDocumentCodecTest, IsFoundByItsBytesWhateverTheName) {
  const std::string pdf = pdfOf({"Found."}, "");
  PhDocumentText document;
  std::string error;
  ASSERT_TRUE(PhDecodeDocument(reinterpret_cast<const uint8_t *>(pdf.data()),
                               pdf.size(), document, "bin", &error))
      << error;
  EXPECT_EQ(document.text, "Found.");
}

TEST_F(PhPdfDocumentCodecTest, SaysWhyItCannotRead) {
  const std::string notPdf = "%PDF-1.4\nnothing else";
  PhPdfDocumentCodec codec;
  PhDocumentText document;
  std::string error;
  EXPECT_FALSE(codec.decode(reinterpret_cast<const uint8_t *>(notPdf.data()),
                            notPdf.size(), document, &error));
  EXPECT_EQ(error, "not a PDF, or a damaged one");
}

} // namespace
