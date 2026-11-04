#pragma once

#include "PhApi.hpp"
#include "PhCalibration.hpp"
#include "PhTextureResource.hpp"
#include <memory>
#include <string>

class PhImage;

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

  // Safe from any thread.
  PhCalibrationBoard getBoard() const;
  void setBoard(const PhCalibrationBoard &board);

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

  // Writes the board's picture to the export path.
  bool exportImage();

  void prepareGpuResources() override;
  void update() override;
  std::shared_ptr<const PhImage> acquireImage() const override;
};
