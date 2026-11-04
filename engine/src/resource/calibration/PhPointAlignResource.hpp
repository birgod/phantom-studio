#pragma once

#include "PhApi.hpp"
#include "PhCalibrationSolve.hpp"
#include "PhTextureResource.hpp"
#include "PhVector.hpp"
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

// Putting a camera or a projector in the world from what it is seen to see:
// mark a pixel for each of some known places. A projector shows this asset --
// it is a texture, a crosshair at the cursor -- and the cursor is walked onto
// each physical mark in turn. A camera's pixels are read off its picture.
//
// With four or more points and the lens as it is, gives where it is. With six
// or more that do not lie on one plane, Solve Lens gives the lens as well: a
// projector's throw and lens shift, without a calibration of their own.
//
// A camera or a projector takes the answer (PhPlaceFromPointsCommand).
class PH_API PhPointAlignResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointAlignResource();
  ~PhPointAlignResource() override;

  // The picture the pixels are of.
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
  std::string getStatus() const;
  void report(const std::string &status, const std::vector<double> &errors);

  void prepareGpuResources() override;
  void update() override;
  std::shared_ptr<const PhImage> acquireImage() const override;
};
