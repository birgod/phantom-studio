#pragma once

#include "calibration/PhCalibrationSolve.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <memory>
#include <string>
#include <vector>

// A place in the world and the pixel it was seen at. An anchor -- a node's id
// -- follows the node; with none, `position` is the place, in the scene's axes.
struct PH_API PhAlignPoint {
  std::string anchor;
  PhVector3f position = PhVector3f::Zero();
  PhVector2f pixel = PhVector2f::Zero();

  bool operator==(const PhAlignPoint &) const = default;
};

class PhTestPatternResource;

// Putting a camera or a projector in the world from what it is seen to see:
// mark a pixel for each of some known places. For a projector, a Test Pattern
// on its output shows a crosshair at the cursor (this tool draws it there), and
// the cursor is walked onto each physical mark in turn. A camera's pixels are
// read off its picture, with no pattern.
//
// With four or more points and the lens as it is, gives where it is. With six
// or more that do not lie on one plane, Solve Lens gives the lens as well: a
// projector's throw and lens shift, without a calibration of their own.
//
// Its last step puts a camera or a projector there (PhPlaceFromPointsCommand).
class PH_API PhPointAlignResource : public PhProcedureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointAlignResource();
  ~PhPointAlignResource() override;

  std::vector<PhProcedureStep> getSteps() const override;

  // The Test Pattern that shows the crosshair, on the projector's output. Its
  // area is then the picture the pixels are of.
  PhRef<PhTestPatternResource> getPattern() const;
  void setPattern(PhRef<PhTestPatternResource> pattern);

  // The picture the pixels are of, with no pattern.
  int getWidth() const;
  void setWidth(int pixels);
  int getHeight() const;
  void setHeight(int pixels);

  PhVector2f getCursor() const;
  void setCursor(const PhVector2f &pixel);
  // The place the next point is of: a node, or `cursorPosition` without one.
  const std::string &getCursorAnchor() const;
  void setCursorAnchor(const std::string &id);
  PhVector3f getCursorPosition() const;
  void setCursorPosition(const PhVector3f &position);

  // Solve the lens as well. Needs six points, not on one plane.
  bool getSolveLens() const;
  void setSolveLens(bool solve);

  std::vector<PhAlignPoint> getPoints() const;
  void setPoints(const std::vector<PhAlignPoint> &points);
  // Takes the cursor as the pixel of the place above.
  void addPoint();
  void removeLastPoint();
  void clearPoints();

  // How far the last solution was from each point, in pixels, for a list to
  // read.
  std::string getPointList() const;
  void report(PhDiagnostic status, const std::vector<double> &errors);

  // The size of the picture the pixels are of: the pattern's area, or the
  // width and height above.
  PhVector2i getPictureSize() const;

private:
  // Puts the cursor and the points on the pattern, if there is one.
  void show();
};
