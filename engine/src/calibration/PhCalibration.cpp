#include "PhCalibration.hpp"
#include "PhReflection.hpp"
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

PhVector3f PhCalibrationBoard::cornerPosition(int id) const {
  const int columns = squaresX - 1;
  const int column = id % columns;
  const int row = id / columns;
  return PhVector3f(
      static_cast<float>(column + 1) * squareLength - 0.5f * width(),
      static_cast<float>(row + 1) * squareLength - 0.5f * height(), 0.0f);
}

bool PhCalibrationBoard::isValid() const {
  return squaresX >= 3 && squaresY >= 3 && squareLength > 0.0f &&
         markerLength > 0.0f && markerLength < squareLength &&
         squaresX * squaresY / 2 <= markersIn(dictionary);
}

PhVector3f phBoardCornerInNode(const PhCalibrationBoard &board, int id) {
  const PhVector3f p = board.cornerPosition(id);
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
}
