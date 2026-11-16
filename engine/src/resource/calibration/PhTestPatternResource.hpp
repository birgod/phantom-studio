#pragma once

#include "calibration/PhGrayCode.hpp"
#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <memory>
#include <string>
#include <vector>

// What a projector or a screen is shown to line it up or to measure it.
// Color is one colour over the area: what a Projector Color Calibrator shows.
// Crosshair is a line through the cursor each way and a cross on each mark:
// what a Point Align shows, walking the cursor onto marks in the room.
enum class PhTestPatternKind : uint8_t {
  Black,
  White,
  GrayCode,
  CircleGrid,
  Color,
  Crosshair,
};

// Which part of the picture shows it. One output can feed several projectors, a
// part of its picture to each.
enum class PhTestPatternArea : uint8_t {
  All,
  TopLeft,
  TopRight,
  BottomLeft,
  BottomRight,
};

// A test pattern as a project asset. It is a texture: put it on a Sprite on the
// canvas of the output it is for, of the same size, and each of its pixels is a
// pixel of the projector. The filters are Nearest for that reason.
class PH_API PhTestPatternResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTestPatternResource();
  ~PhTestPatternResource() override;

  PhTestPatternKind getPattern() const;
  void setPattern(PhTestPatternKind pattern);
  PhTestPatternArea getArea() const;
  void setArea(PhTestPatternArea area);
  int getWidth() const;
  void setWidth(int pixels);
  int getHeight() const;
  void setHeight(int pixels);

  // Which picture of the Gray code sequence is showing.
  int getStep() const;
  void setStep(int step);
  int getStepCount() const;
  // The next and the one before, whichever pattern it is: through the kinds,
  // and through the sequence on the way.
  void next();
  void previous();

  int getCircleColumns() const;
  void setCircleColumns(int columns);
  int getCircleRows() const;
  void setCircleRows(int rows);
  float getCircleDiameter() const; // pixels
  void setCircleDiameter(float pixels);
  // Dark on light rather than light on dark. A projector throws what is light,
  // so light on dark leaves the room alone.
  bool getDarkOnLight() const;
  void setDarkOnLight(bool dark);

  // What Color shows, as sent to the projector (alpha is not used).
  PhColor getColor() const;
  void setColor(const PhColor &color);

  // What Crosshair shows, in the area's pixels. A Point Align sets them.
  PhVector2f getCursor() const;
  void setCursor(const PhVector2f &pixel);
  std::vector<PhVector2f> getMarks() const;
  void setMarks(const std::vector<PhVector2f> &pixels);

  // Where the Gray code goes. Safe from any thread.
  PhGrayCodeLayout getLayout() const;
  PhDiagnostic getStatus() const;

  void prepareGpuResources() override;
  void update() override;
  // It changes when told to, with no one telling the scene.
  bool isLive() const override { return true; }
  std::shared_ptr<const PhImage> acquireImage() const override;
};
