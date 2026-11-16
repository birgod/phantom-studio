#include "calibration/PhBoardPrint.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <vector>

namespace {

constexpr float kMarkerShare = 0.75f;
constexpr float kCircleShare = 0.5f;
constexpr float kPointsPerMillimetre = 72.0f / 25.4f;
// Room under the board for the line and its caption.
constexpr float kNoteMillimetres = 7.0f;
constexpr float kCheckLineMillimetres = 100.0f;

void setSpacing(PhCalibrationBoard &board, float metres) {
  board.spacing = metres;
  board.markerLength = metres * kMarkerShare;
  board.circleDiameter = metres * kCircleShare;
}

} // namespace

PhPaperMillimetres phPaperMillimetres(PhPaperSize paper, bool landscape) {
  PhPaperMillimetres size;
  switch (paper) {
  case PhPaperSize::A5:
    size = {148.0f, 210.0f};
    break;
  case PhPaperSize::A4:
    size = {210.0f, 297.0f};
    break;
  case PhPaperSize::A3:
    size = {297.0f, 420.0f};
    break;
  case PhPaperSize::A2:
    size = {420.0f, 594.0f};
    break;
  case PhPaperSize::A1:
    size = {594.0f, 841.0f};
    break;
  case PhPaperSize::A0:
    size = {841.0f, 1189.0f};
    break;
  case PhPaperSize::Letter:
    size = {215.9f, 279.4f};
    break;
  case PhPaperSize::Tabloid:
    size = {279.4f, 431.8f};
    break;
  }
  if (landscape)
    std::swap(size.width, size.height);
  return size;
}

PhCalibrationBoard phBoardForPaper(PhCalibrationBoard board, PhPaperSize paper,
                                   bool landscape, float marginMillimetres) {
  const PhPaperMillimetres page = phPaperMillimetres(paper, landscape);
  const float width = page.width - 2.0f * marginMillimetres;
  const float height = page.height - 2.0f * marginMillimetres;
  const float cell = std::floor(
      std::min(width / static_cast<float>(std::max(board.cellsAcross(), 1)),
               height / static_cast<float>(std::max(board.cellsDown(), 1))));
  setSpacing(board, std::max(cell, 0.0f) * 0.001f);
  return board;
}

int phScreenPixelsPerCell(const PhCalibrationBoard &board, int screenWidth,
                          int screenHeight) {
  return std::min(screenWidth / std::max(board.cellsAcross(), 1),
                  screenHeight / std::max(board.cellsDown(), 1));
}

PhCalibrationBoard phBoardForScreen(PhCalibrationBoard board, int screenWidth,
                                    int screenHeight, float widthMillimetres) {
  const int pixels = phScreenPixelsPerCell(board, screenWidth, screenHeight);
  const float metresPerPixel =
      0.001f * widthMillimetres / static_cast<float>(std::max(screenWidth, 1));
  setSpacing(board, static_cast<float>(pixels) * metresPerPixel);
  return board;
}

std::shared_ptr<PhImage> phBoardOnPage(const PhImage &image, int width,
                                       int height, uint8_t around) {
  auto page = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  page->fill(around, around, around, 255);
  const int columns = std::min(image.width(), width);
  const int rows = std::min(image.height(), height);
  const int left = (width - columns) / 2;
  const int top = (height - rows) / 2;
  for (int y = 0; y < rows; ++y)
    std::memcpy(page->data() +
                    (static_cast<size_t>(top + y) * width + left) * 4,
                image.data() + static_cast<size_t>(y) * image.width() * 4,
                static_cast<size_t>(columns) * 4);
  return page;
}

std::string phBoardPdf(const PhImage &image, const PhCalibrationBoard &board,
                       PhPaperMillimetres page) {
  const float pageWidth = page.width * kPointsPerMillimetre;
  const float pageHeight = page.height * kPointsPerMillimetre;
  const float boardWidth = board.width() * 1000.0f * kPointsPerMillimetre;
  const float boardHeight = board.height() * 1000.0f * kPointsPerMillimetre;
  const float left = 0.5f * (pageWidth - boardWidth);
  const float bottom = 0.5f * (pageHeight - boardHeight);

  std::string content =
      std::format("q {:.3f} 0 0 {:.3f} {:.3f} {:.3f} cm /Im0 Do Q\n",
                  boardWidth, boardHeight, left, bottom);
  const float line = kCheckLineMillimetres * kPointsPerMillimetre;
  if (bottom >= kNoteMillimetres * kPointsPerMillimetre && line <= pageWidth) {
    const float y = 0.5f * bottom - 2.0f;
    const float x = 0.5f * (pageWidth - line);
    constexpr float kTick = 3.0f;
    content += std::format("0.5 w {0:.3f} {1:.3f} m {2:.3f} {1:.3f} l S "
                           "{0:.3f} {3:.3f} m {0:.3f} {4:.3f} l S "
                           "{2:.3f} {3:.3f} m {2:.3f} {4:.3f} l S\n",
                           x, y, x + line, y - kTick, y + kTick);
    const bool squares = board.pattern == PhBoardPattern::ChArUco ||
                         board.pattern == PhBoardPattern::Chessboard;
    content += std::format(
        "BT /F1 7 Tf {:.3f} {:.3f} Td ({} x {} {} {:.1f} mm. Print at 100%, "
        "not fitted to the page: this line must measure 100 mm.) Tj ET\n",
        x - 30.0f, y + 6.0f, board.columns, board.rows,
        squares ? "squares of" : "circles, spaced", board.spacing * 1000.0f);
  }

  // The picture as grey, a byte a pixel, drawn without smoothing so a square's
  // edge stays on it however the page is scaled to the printer.
  const int width = image.width();
  const int height = image.height();
  std::string pixels(static_cast<size_t>(width) * height, '\0');
  for (size_t i = 0; i < pixels.size(); ++i)
    pixels[i] = static_cast<char>(image.data()[i * 4]);

  std::string pdf = "%PDF-1.4\n";
  std::vector<size_t> offsets;
  const auto object = [&](const std::string &body) {
    offsets.push_back(pdf.size());
    pdf += std::format("{} 0 obj\n", offsets.size()) + body + "\nendobj\n";
  };
  object("<< /Type /Catalog /Pages 2 0 R >>");
  object("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
  object(
      std::format("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {:.2f} {:.2f}] "
                  "/Contents 4 0 R /Resources << /XObject << /Im0 5 0 R >> "
                  "/Font << /F1 6 0 R >> >> >>",
                  pageWidth, pageHeight));
  object(std::format("<< /Length {} >>\nstream\n", content.size()) + content +
         "endstream");
  object(std::format("<< /Type /XObject /Subtype /Image /Width {} /Height {} "
                     "/ColorSpace /DeviceGray /BitsPerComponent 8 /Interpolate "
                     "false /Length {} >>\nstream\n",
                     width, height, pixels.size()) +
         pixels + "\nendstream");
  object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");

  const size_t xref = pdf.size();
  pdf += std::format("xref\n0 {}\n0000000000 65535 f \n", offsets.size() + 1);
  for (const size_t offset : offsets)
    pdf += std::format("{:010} 00000 n \n", offset);
  pdf +=
      std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n",
                  offsets.size() + 1, xref);
  return pdf;
}

PH_REGISTRATION {
  PhEnum<PhPaperSize>("PaperSize")
      .module("Calibration")
      .value("A5", PhPaperSize::A5)
      .value("A4", PhPaperSize::A4)
      .value("A3", PhPaperSize::A3)
      .value("A2", PhPaperSize::A2)
      .value("A1", PhPaperSize::A1)
      .value("A0", PhPaperSize::A0)
      .value("Letter", PhPaperSize::Letter)
      .value("Tabloid", PhPaperSize::Tabloid);
}
