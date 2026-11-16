#pragma once

#include "calibration/PhCalibration.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>

class PhImage;

// Sizing a calibration board for what it is going to be shown on: the size of
// a square follows from a sheet of paper or a screen, so nobody has to work it
// out, and printing it comes out the size it says.

enum class PhPaperSize : uint8_t { A5, A4, A3, A2, A1, A0, Letter, Tabloid };

struct PhPaperMillimetres {
  float width = 0.0f;
  float height = 0.0f;
};

// Portrait, or landscape when asked.
PH_API PhPaperMillimetres phPaperMillimetres(PhPaperSize paper, bool landscape);

// The board with cells of the largest whole millimetres that fit on the sheet
// inside its margin: a number to check with a ruler. A marker is three quarters
// of its square, a circle half of its cell.
PH_API PhCalibrationBoard phBoardForPaper(PhCalibrationBoard board,
                                          PhPaperSize paper, bool landscape,
                                          float marginMillimetres);

// The same for a screen of this many pixels and this visible width, with
// cells of a whole number of pixels, so each is drawn exactly.
PH_API PhCalibrationBoard phBoardForScreen(PhCalibrationBoard board,
                                           int screenWidth, int screenHeight,
                                           float widthMillimetres);
PH_API int phScreenPixelsPerCell(const PhCalibrationBoard &board,
                                 int screenWidth, int screenHeight);

// `image` (RGBA8, the board edge to edge) in the middle of one of this size, of
// this grey around it.
PH_API std::shared_ptr<PhImage> phBoardOnPage(const PhImage &image, int width,
                                              int height, uint8_t around = 255);

// A one page PDF of this size with the board in the middle at its true size.
// A PDF rather than a picture because a page size is what it is made of: a
// printer told "100%" prints it to scale, where a picture is fitted to the
// sheet. Under the board, if the margin has room, a line of 100 mm to check
// that with.
PH_API std::string phBoardPdf(const PhImage &image,
                              const PhCalibrationBoard &board,
                              PhPaperMillimetres page);
