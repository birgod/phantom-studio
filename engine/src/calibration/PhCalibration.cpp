#include "calibration/PhCalibration.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Optical convention <-> scene: y flips. Its own inverse.
PhMatrix4f mirror() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(1, 1) = -1.0f;
  return m;
}

int markersIn(PhArucoDictionary dictionary) {
  constexpr int kSizes[] = {50, 100, 250, 1000};
  return kSizes[static_cast<int>(dictionary) % 4];
}

} // namespace

int PhCalibrationBoard::pointColumns() const {
  return pattern == PhBoardPattern::ChArUco ||
                 pattern == PhBoardPattern::Chessboard
             ? columns - 1
             : columns;
}

int PhCalibrationBoard::pointRows() const {
  return pattern == PhBoardPattern::ChArUco ||
                 pattern == PhBoardPattern::Chessboard
             ? rows - 1
             : rows;
}

int PhCalibrationBoard::cellsAcross() const {
  switch (pattern) {
  case PhBoardPattern::Chessboard:
    return columns + 2;
  case PhBoardPattern::AsymmetricCircles:
    return 2 * columns;
  default:
    return columns;
  }
}

int PhCalibrationBoard::cellsDown() const {
  return pattern == PhBoardPattern::Chessboard ? rows + 2 : rows;
}

PhVector2f PhCalibrationBoard::pointCell(int id) const {
  const int across = std::max(pointColumns(), 1);
  const int column = id % across;
  const int row = id / across;
  switch (pattern) {
  case PhBoardPattern::ChArUco:
    return PhVector2f(static_cast<float>(column + 1),
                      static_cast<float>(row + 1));
  case PhBoardPattern::Chessboard:
    return PhVector2f(static_cast<float>(column + 2),
                      static_cast<float>(row + 2));
  case PhBoardPattern::Circles:
    return PhVector2f(static_cast<float>(column) + 0.5f,
                      static_cast<float>(row) + 0.5f);
  case PhBoardPattern::AsymmetricCircles:
    return PhVector2f(static_cast<float>(2 * column + row % 2) + 0.5f,
                      static_cast<float>(row) + 0.5f);
  }
  return PhVector2f::Zero();
}

PhVector3f PhCalibrationBoard::pointPosition(int id) const {
  const PhVector2f cell = pointCell(id);
  return PhVector3f(cell.x() * spacing - 0.5f * width(),
                    cell.y() * spacing - 0.5f * height(), 0.0f);
}

bool PhCalibrationBoard::hasWayUp() const {
  switch (pattern) {
  case PhBoardPattern::ChArUco:
    return true;
  case PhBoardPattern::Chessboard:
    // Half a turn swaps the colours of the squares only if the two counts add
    // up to an odd number.
    return (columns + rows) % 2 != 0;
  case PhBoardPattern::Circles:
    return false;
  case PhBoardPattern::AsymmetricCircles:
    return rows % 2 != 0;
  }
  return false;
}

bool PhCalibrationBoard::isValid() const {
  if (columns < 3 || rows < 3 || !(spacing > 0.0f))
    return false;
  switch (pattern) {
  case PhBoardPattern::ChArUco:
    return markerLength > 0.0f && markerLength < spacing &&
           columns * rows / 2 <= markersIn(dictionary);
  case PhBoardPattern::Chessboard:
    return columns != rows;
  case PhBoardPattern::Circles:
    return columns != rows && circleDiameter > 0.0f && circleDiameter < spacing;
  case PhBoardPattern::AsymmetricCircles:
    return circleDiameter > 0.0f && circleDiameter < spacing;
  }
  return false;
}

bool phBoardsConfusable(const PhCalibrationBoard &a,
                        const PhCalibrationBoard &b) {
  return a.pattern == b.pattern &&
         (a.pattern != PhBoardPattern::ChArUco || a.dictionary == b.dictionary);
}

PhVector3f phBoardPointInNode(const PhCalibrationBoard &board, int id) {
  const PhVector3f p = board.pointPosition(id);
  return PhVector3f(p.x(), -p.y(), p.z());
}

PhBoardView phBoardViewOf(const PhBoardDetection &detection) {
  PhBoardView view;
  view.width = detection.width;
  view.height = detection.height;
  view.ids = detection.ids;
  view.pixels.reserve(detection.pixels.size() * 2);
  for (const PhVector2f &pixel : detection.pixels) {
    view.pixels.push_back(pixel.x());
    view.pixels.push_back(pixel.y());
  }
  return view;
}

float phBoardViewDistance(const PhBoardView &a, const PhBoardView &b) {
  constexpr int kEnough = 4;
  float sum = 0.0f;
  int shared = 0;
  for (size_t i = 0; i < a.ids.size(); ++i)
    for (size_t j = 0; j < b.ids.size(); ++j)
      if (a.ids[i] == b.ids[j]) {
        sum += std::hypot(a.pixels[2 * i] - b.pixels[2 * j],
                          a.pixels[2 * i + 1] - b.pixels[2 * j + 1]);
        ++shared;
        break;
      }
  return shared < kEnough ? -1.0f : sum / static_cast<float>(shared);
}

float phBoardViewShapeDistance(const PhBoardView &a, const PhBoardView &b) {
  constexpr size_t kEnough = 4;
  std::vector<PhVector2f> pa, pb;
  for (size_t i = 0; i < a.ids.size(); ++i)
    for (size_t j = 0; j < b.ids.size(); ++j)
      if (a.ids[i] == b.ids[j]) {
        pa.emplace_back(a.pixels[2 * i], a.pixels[2 * i + 1]);
        pb.emplace_back(b.pixels[2 * j], b.pixels[2 * j + 1]);
        break;
      }
  if (pa.size() < kEnough)
    return -1.0f;
  const auto centred = [](std::vector<PhVector2f> &points) {
    PhVector2f mean = PhVector2f::Zero();
    for (const PhVector2f &p : points)
      mean += p;
    mean /= static_cast<float>(points.size());
    float spread = 0.0f;
    for (PhVector2f &p : points) {
      p -= mean;
      spread += p.norm();
    }
    return spread / static_cast<float>(points.size());
  };
  const float spreadA = centred(pa);
  const float spreadB = centred(pb);
  if (!(spreadA > 0.0f) || !(spreadB > 0.0f))
    return -1.0f;
  float sum = 0.0f;
  for (size_t i = 0; i < pa.size(); ++i)
    sum += (pa[i] - pb[i] * (spreadA / spreadB)).norm();
  return sum / static_cast<float>(pa.size());
}

PhMatrix4f phCameraWorldFromPose(const PhMatrix4f &opticalFromObject,
                                 const PhMatrix4f &objectWorld) {
  return PhMatrix4f(objectWorld * mirror() * opticalFromObject.inverse() *
                    mirror());
}

PH_REGISTRATION {
  PhEnum<PhArucoDictionary>("ArucoDictionary")
      .module("Calibration")
      .value("Dict4x4_50", PhArucoDictionary::Dict4x4_50)
      .value("Dict4x4_100", PhArucoDictionary::Dict4x4_100)
      .value("Dict4x4_250", PhArucoDictionary::Dict4x4_250)
      .value("Dict4x4_1000", PhArucoDictionary::Dict4x4_1000)
      .value("Dict5x5_50", PhArucoDictionary::Dict5x5_50)
      .value("Dict5x5_100", PhArucoDictionary::Dict5x5_100)
      .value("Dict5x5_250", PhArucoDictionary::Dict5x5_250)
      .value("Dict5x5_1000", PhArucoDictionary::Dict5x5_1000)
      .value("Dict6x6_50", PhArucoDictionary::Dict6x6_50)
      .value("Dict6x6_100", PhArucoDictionary::Dict6x6_100)
      .value("Dict6x6_250", PhArucoDictionary::Dict6x6_250)
      .value("Dict6x6_1000", PhArucoDictionary::Dict6x6_1000)
      .value("Dict7x7_50", PhArucoDictionary::Dict7x7_50)
      .value("Dict7x7_100", PhArucoDictionary::Dict7x7_100)
      .value("Dict7x7_250", PhArucoDictionary::Dict7x7_250)
      .value("Dict7x7_1000", PhArucoDictionary::Dict7x7_1000);

  PhEnum<PhBoardPattern>("BoardPattern")
      .module("Calibration")
      .value("ChArUco", PhBoardPattern::ChArUco)
      .value("Chessboard", PhBoardPattern::Chessboard)
      .value("Circles", PhBoardPattern::Circles)
      .value("AsymmetricCircles", PhBoardPattern::AsymmetricCircles);

  PhEnum<PhLensModel>("LensModel")
      .module("Calibration")
      .value("Radial2", PhLensModel::Radial2)
      .value("Radial3", PhLensModel::Radial3)
      .value("Rational", PhLensModel::Rational)
      .value("Fisheye", PhLensModel::Fisheye);

  PhType<PhBoardView>("BoardView")
      .module("Calibration")
      .constructor<>()
      .property("width", &PhBoardView::width)
      .property("height", &PhBoardView::height)
      .property("ids", &PhBoardView::ids)
      .property("pixels", &PhBoardView::pixels);

  PhType<PhCameraGroupView>("CameraGroupView")
      .module("Calibration")
      .constructor<>()
      .property("cameras", &PhCameraGroupView::cameras);
}
