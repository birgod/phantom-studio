#pragma once

#include "calibration/PhBoardPrint.hpp"
#include "calibration/PhCalibration.hpp"
#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <memory>
#include <string>

class PhImage;

// What a board's size follows from.
//   Paper   a sheet: cells of the largest whole millimetres that fit
//   Screen  a screen's pixels and its measured width: cells of whole pixels
//   Custom  the lengths as typed: a board that already exists
enum class PhCalibrationBoardSizing : uint8_t { Paper, Screen, Custom };

// A calibration board as a project asset. It is a texture: shown on a sprite, a
// monitor or a projector it is the board itself, and exportImage() writes it
// for printing. What counts is that the cells come out the size it says.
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

  PhBoardPattern getPattern() const;
  void setPattern(PhBoardPattern pattern);
  int getColumns() const;
  void setColumns(int count);
  int getRows() const;
  void setRows(int count);
  float getSpacing() const;
  void setSpacing(float metres);
  float getMarkerLength() const;
  void setMarkerLength(float metres);
  float getCircleDiameter() const;
  void setCircleDiameter(float metres);
  bool getLightOnDark() const;
  void setLightOnDark(bool light);
  PhArucoDictionary getDictionary() const;
  void setDictionary(PhArucoDictionary dictionary);
  int getPixelsPerCell() const;
  void setPixelsPerCell(int pixels);
  const std::string &getExportPath() const;
  void setExportPath(const std::string &path);

  PhDiagnostic getStatus() const;

  // Where a point falls on a Screen board's own picture, in pixels with their
  // centres at whole coordinates: what a projector showing it throws from
  // there. False for a board not sized to a screen.
  bool screenPixelOfPoint(int id, PhVector2f &pixel) const;

  // Writes the board to the export path: a PDF at its true size on its sheet,
  // or a PNG (a page at 300 dpi for paper, the screen's pixels for a screen).
  bool exportImage();

  void prepareGpuResources() override;
  void update() override;
  std::shared_ptr<const PhImage> acquireImage() const override;
};
