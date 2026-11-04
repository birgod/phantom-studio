#include "PhCalibrationBoardResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>

struct PhCalibrationBoardResource::Impl {
  mutable std::mutex mutex;
  PhCalibrationBoard board;
  int pixelsPerSquare = 100;
  std::string exportPath;
  // Null until drawn, and again when the board changes.
  std::shared_ptr<const PhImage> image;
  std::atomic<bool> stale{true};
  std::atomic<bool> enabled{false};

  std::shared_ptr<const PhImage> drawn() {
    PhCalibrationBoard current;
    int pixels = 0;
    {
      std::lock_guard lock(mutex);
      if (image && !stale)
        return image;
      current = board;
      pixels = pixelsPerSquare;
    }
    auto *server = PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
    std::shared_ptr<const PhImage> picture =
        server ? server->drawBoard(current, pixels) : nullptr;
    std::lock_guard lock(mutex);
    // A provider that has not arrived yet is asked again next time.
    stale = !picture;
    image = picture;
    return image;
  }
};

PhCalibrationBoardResource::PhCalibrationBoardResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhCalibrationBoardResource::~PhCalibrationBoardResource() = default;

PhCalibrationBoard PhCalibrationBoardResource::getBoard() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->board;
}

void PhCalibrationBoardResource::setBoard(const PhCalibrationBoard &board) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->board == board)
      return;
    _impl->board = board;
    _impl->stale = true;
  }
  notifyPropertyChanged();
}

#define PH_BOARD_FIELD(Type, Getter, Setter, field, name)                      \
  Type PhCalibrationBoardResource::Getter() const {                            \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->board.field;                                                 \
  }                                                                            \
  void PhCalibrationBoardResource::Setter(Type value) {                        \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->board.field == value)                                         \
        return;                                                                \
      _impl->board.field = value;                                              \
      _impl->stale = true;                                                     \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_BOARD_FIELD(int, getSquaresX, setSquaresX, squaresX, "squaresX")
PH_BOARD_FIELD(int, getSquaresY, setSquaresY, squaresY, "squaresY")
PH_BOARD_FIELD(float, getSquareLength, setSquareLength, squareLength,
               "squareLength")
PH_BOARD_FIELD(float, getMarkerLength, setMarkerLength, markerLength,
               "markerLength")
PH_BOARD_FIELD(PhArucoDictionary, getDictionary, setDictionary, dictionary,
               "dictionary")

#undef PH_BOARD_FIELD

int PhCalibrationBoardResource::getPixelsPerSquare() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pixelsPerSquare;
}

void PhCalibrationBoardResource::setPixelsPerSquare(int pixels) {
  pixels = std::clamp(pixels, 8, 1024);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->pixelsPerSquare == pixels)
      return;
    _impl->pixelsPerSquare = pixels;
    _impl->stale = true;
  }
  notifyPropertyChanged("pixelsPerSquare");
}

const std::string &PhCalibrationBoardResource::getExportPath() const {
  return _impl->exportPath;
}

void PhCalibrationBoardResource::setExportPath(const std::string &path) {
  if (_impl->exportPath == path)
    return;
  _impl->exportPath = path;
  notifyPropertyChanged("exportPath");
}

std::string PhCalibrationBoardResource::getStatus() const {
  const PhCalibrationBoard board = getBoard();
  if (!board.isValid())
    return "This board cannot exist: it needs at least 3 x 3 squares, a marker "
           "smaller than its square, and a dictionary with a marker for each "
           "white square.";
  auto *server = PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider())
    return "Nothing here can draw it: enable the OpenCV plugin.";
  return std::format("{} corners. Printed, each square must measure {:.1f} mm.",
                     board.cornerCount(), board.squareLength * 1000.0f);
}

bool PhCalibrationBoardResource::exportImage() {
  const std::string path = PhFilePath::resolve(_impl->exportPath);
  if (path.empty()) {
    PH_LOG_WARN("Calibration board: choose where to export it first.");
    return false;
  }
  const auto image = _impl->drawn();
  if (!image) {
    PH_LOG_WARN("Calibration board: {}", getStatus());
    return false;
  }
  if (!image->save(path.c_str())) {
    PH_LOG_WARN("Calibration board: could not write {}", path);
    return false;
  }
  return true;
}

void PhCalibrationBoardResource::prepareGpuResources() {
  _impl->enabled = true;
  if (const auto image = _impl->drawn())
    uploadImageToGpu(*image);
}

void PhCalibrationBoardResource::update() {
  if (_impl->enabled && _impl->stale) {
    markGpuDirty();
    prepareGpuResources();
  }
}

std::shared_ptr<const PhImage>
PhCalibrationBoardResource::acquireImage() const {
  return _impl->drawn();
}

PH_REGISTRATION {
  PhType<PhCalibrationBoardResource>("CalibrationBoardResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "layout-board-split")
      .type_meta("label", std::string("Calibration Board"))
      .property("squaresX", &PhCalibrationBoardResource::getSquaresX,
                &PhCalibrationBoardResource::setSquaresX)
      .meta(PhMeta::Min, 3)
      .property("squaresY", &PhCalibrationBoardResource::getSquaresY,
                &PhCalibrationBoardResource::setSquaresY)
      .meta(PhMeta::Min, 3)
      .property("squareLength", &PhCalibrationBoardResource::getSquareLength,
                &PhCalibrationBoardResource::setSquareLength)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Description,
            "One square, in metres, as it actually measures. Everything a "
            "calibration says about distance comes from this number.")
      .property("markerLength", &PhCalibrationBoardResource::getMarkerLength,
                &PhCalibrationBoardResource::setMarkerLength)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .property("dictionary", &PhCalibrationBoardResource::getDictionary,
                &PhCalibrationBoardResource::setDictionary)
      .property("pixelsPerSquare",
                &PhCalibrationBoardResource::getPixelsPerSquare,
                &PhCalibrationBoardResource::setPixelsPerSquare)
      .meta(PhMeta::Min, 8)
      .meta(PhMeta::Max, 1024)
      .property("exportPath", &PhCalibrationBoardResource::getExportPath,
                &PhCalibrationBoardResource::setExportPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "PNG (*.png)")
      .readonly_property("status", &PhCalibrationBoardResource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("exportImage", &PhCalibrationBoardResource::exportImage)
      .meta(PhMeta::AssetAction, "Export Image")
      .meta(PhMeta::Description,
            "Writes the board's picture to the export path, for printing.");
}
