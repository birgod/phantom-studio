#pragma once

#include "PhApi.hpp"
#include "PhBoardPrint.hpp"
#include "PhCalibration.hpp"
#include "PhTextureResource.hpp"
#include <memory>
#include <string>

class PhImage;

// What a board's size follows from.
//   Paper   a sheet: squares of the largest whole millimetres that fit
//   Screen  a screen's pixels and its measured width: squares of whole pixels
//   Custom  the lengths as typed: a board that already exists
enum class PhCalibrationBoardSizing : uint8_t { Paper, Screen, Custom };

// A calibration board as a project asset. It is a texture: shown on a sprite, a
// monitor or a projector it is the board itself, and exportImage() writes it
// for printing. What counts is that the squares come out the size it says.
class PH_API PhCalibrationBoardResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCalibrationBoardResource();
  ~PhCalibrationBoardResource() override;

  // The board as it stands, however it is sized. Safe from any thread.
  PhCalibrationBoard getBoard() const;
  // A board of exactly these lengths (Custom).
  void setBoard(const PhCalibrationBoard &board);

  PhCalibrationBoardSizing getSizing() const;
  void setSizing(PhCalibrationBoardSizing sizing);
  PhPaperSize getPaper() const;
  void setPaper(PhPaperSize paper);
  bool getLandscape() const;
  void setLandscape(bool landscape);
  float getMargin() const; // millimetres
  void setMargin(float millimetres);
  int getScreenWidth() const;
  void setScreenWidth(int pixels);
  int getScreenHeight() const;
  void setScreenHeight(int pixels);
  float getScreenWidthMm() const;
  void setScreenWidthMm(float millimetres);

  int getSquaresX() const;
  void setSquaresX(int squares);
  int getSquaresY() const;
  void setSquaresY(int squares);
  float getSquareLength() const;
  void setSquareLength(float metres);
  float getMarkerLength() const;
  void setMarkerLength(float metres);
  PhArucoDictionary getDictionary() const;
  void setDictionary(PhArucoDictionary dictionary);
  int getPixelsPerSquare() const;
  void setPixelsPerSquare(int pixels);
  const std::string &getExportPath() const;
  void setExportPath(const std::string &path);

  std::string getStatus() const;

  // Where a corner falls on a Screen board's own picture, in pixels with their
  // centres at whole coordinates: what a projector showing it throws from
  // there. False for a board not sized to a screen.
  bool screenPixelOfCorner(int id, PhVector2f &pixel) const;

  // Writes the board to the export path: a PDF at its true size on its sheet,
  // or a PNG (a page at 300 dpi for paper, the screen's pixels for a screen).
  bool exportImage();

  void prepareGpuResources() override;
  void update() override;
  std::shared_ptr<const PhImage> acquireImage() const override;
};
