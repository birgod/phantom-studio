#include "PhCalibrationBoardResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <format>
#include <mutex>

namespace {

constexpr int kPrintDpi = 300;

} // namespace

struct PhCalibrationBoardResource::Impl {
  mutable std::mutex mutex;
  // The squares and the dictionary; the lengths only count for Custom.
  PhCalibrationBoard board = [] {
    PhCalibrationBoard start;
    start.squaresX = 10;
    start.squaresY = 7;
    return start;
  }();
  PhCalibrationBoardSizing sizing = PhCalibrationBoardSizing::Paper;
  PhPaperSize paper = PhPaperSize::A4;
  bool landscape = true;
  float margin = 10.0f;
  int screenWidth = 1920;
  int screenHeight = 1080;
  float screenWidthMm = 600.0f;
  int pixelsPerSquare = 100;
  std::string exportPath;
  // Null until drawn, and again when the board changes.
  std::shared_ptr<const PhImage> image;
  std::atomic<bool> stale{true};
  std::atomic<bool> enabled{false};

  // Called with `mutex` held.
  PhCalibrationBoard current() const {
    switch (sizing) {
    case PhCalibrationBoardSizing::Paper:
      return phBoardForPaper(board, paper, landscape, margin);
    case PhCalibrationBoardSizing::Screen:
      return phBoardForScreen(board, screenWidth, screenHeight, screenWidthMm);
    default:
      return board;
    }
  }

  std::shared_ptr<const PhImage> drawn() {
    PhCalibrationBoard description;
    PhCalibrationBoardSizing how;
    int pixels = 0;
    int pageWidth = 0;
    int pageHeight = 0;
    {
      std::lock_guard lock(mutex);
      if (image && !stale)
        return image;
      description = current();
      how = sizing;
      pixels = pixelsPerSquare;
      pageWidth = screenWidth;
      pageHeight = screenHeight;
    }
    auto *server = PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
    if (how == PhCalibrationBoardSizing::Screen)
      pixels = phScreenPixelsPerSquare(description, pageWidth, pageHeight);
    std::shared_ptr<const PhImage> picture =
        server && pixels > 0 ? server->drawBoard(description, pixels) : nullptr;
    // A whole screen, so shown across one it stays pixel for pixel.
    if (picture && how == PhCalibrationBoardSizing::Screen)
      picture = phBoardOnPage(*picture, pageWidth, pageHeight);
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
  return _impl->current();
}

void PhCalibrationBoardResource::setBoard(const PhCalibrationBoard &board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->board = board;
    _impl->sizing = PhCalibrationBoardSizing::Custom;
    _impl->stale = true;
  }
  notifyPropertyChanged();
}

// A setting that changes the picture.
#define PH_BOARD_SETTING(Type, Getter, Setter, member, name)                   \
  Type PhCalibrationBoardResource::Getter() const {                            \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhCalibrationBoardResource::Setter(Type value) {                        \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
      _impl->stale = true;                                                     \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_BOARD_SETTING(PhCalibrationBoardSizing, getSizing, setSizing, sizing,
                 "sizing")
PH_BOARD_SETTING(PhPaperSize, getPaper, setPaper, paper, "paper")
PH_BOARD_SETTING(bool, getLandscape, setLandscape, landscape, "landscape")
PH_BOARD_SETTING(float, getMargin, setMargin, margin, "margin")
PH_BOARD_SETTING(int, getScreenWidth, setScreenWidth, screenWidth,
                 "screenWidth")
PH_BOARD_SETTING(int, getScreenHeight, setScreenHeight, screenHeight,
                 "screenHeight")
PH_BOARD_SETTING(float, getScreenWidthMm, setScreenWidthMm, screenWidthMm,
                 "screenWidthMm")
PH_BOARD_SETTING(int, getSquaresX, setSquaresX, board.squaresX, "squaresX")
PH_BOARD_SETTING(int, getSquaresY, setSquaresY, board.squaresY, "squaresY")
PH_BOARD_SETTING(PhArucoDictionary, getDictionary, setDictionary,
                 board.dictionary, "dictionary")

#undef PH_BOARD_SETTING

// The lengths read as they stand, and what is typed is for Custom.
float PhCalibrationBoardResource::getSquareLength() const {
  return getBoard().squareLength;
}

void PhCalibrationBoardResource::setSquareLength(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->board.squareLength == metres)
      return;
    _impl->board.squareLength = metres;
    _impl->stale = true;
  }
  notifyPropertyChanged("squareLength");
}

float PhCalibrationBoardResource::getMarkerLength() const {
  return getBoard().markerLength;
}

void PhCalibrationBoardResource::setMarkerLength(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->board.markerLength == metres)
      return;
    _impl->board.markerLength = metres;
    _impl->stale = true;
  }
  notifyPropertyChanged("markerLength");
}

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
  const PhCalibrationBoardSizing sizing = getSizing();
  if (!board.isValid())
    return sizing == PhCalibrationBoardSizing::Custom
               ? "This board cannot exist: it needs at least 3 x 3 squares, a "
                 "marker smaller than its square, and a dictionary with a "
                 "marker for each white square."
               : "This many squares do not fit, or the dictionary has too few "
                 "markers for them.";
  auto *server = PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider())
    return "Nothing here can draw it: enable the OpenCV plugin.";
  const float square = board.squareLength * 1000.0f;
  if (sizing == PhCalibrationBoardSizing::Paper)
    return std::format("Squares of {:.0f} mm, {} corners. Print at 100%, then "
                       "check a square with a ruler.",
                       square, board.cornerCount());
  if (sizing == PhCalibrationBoardSizing::Screen)
    return std::format(
        "Squares of {} px, {:.1f} mm if the width is right: "
        "check one with a ruler. {} corners.",
        phScreenPixelsPerSquare(board, getScreenWidth(), getScreenHeight()),
        square, board.cornerCount());
  return std::format("Squares of {:.1f} mm, {} corners.", square,
                     board.cornerCount());
}

bool PhCalibrationBoardResource::exportImage() {
  const std::string path = PhFilePath::resolve(_impl->exportPath);
  if (path.empty()) {
    PH_LOG_WARN("Calibration board: choose where to export it first.");
    return false;
  }
  auto *server = PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
  const PhCalibrationBoard board = getBoard();
  const PhCalibrationBoardSizing sizing = getSizing();
  if (!server || !board.isValid()) {
    PH_LOG_WARN("Calibration board: {}", getStatus());
    return false;
  }
  const size_t dot = path.find_last_of('.');
  std::string extension = dot == std::string::npos ? "" : path.substr(dot);
  std::ranges::transform(extension, extension.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });

  float margin;
  {
    std::lock_guard lock(_impl->mutex);
    margin = _impl->margin;
  }
  const PhPaperMillimetres page =
      sizing == PhCalibrationBoardSizing::Paper
          ? phPaperMillimetres(getPaper(), getLandscape())
          : PhPaperMillimetres{board.width() * 1000.0f + 2.0f * margin,
                               board.height() * 1000.0f + 2.0f * margin};

  if (extension == ".pdf") {
    const auto image = _impl->drawn();
    if (!image || sizing == PhCalibrationBoardSizing::Screen) {
      PH_LOG_WARN("Calibration board: {}",
                  image ? "a board for a screen is exported as a PNG."
                        : getStatus());
      return false;
    }
    const std::string pdf = phBoardPdf(*image, board, page);
    PhFile file(path);
    if (!file.open(PhFile::WriteOnly | PhFile::Truncate) || !file.write(pdf)) {
      PH_LOG_WARN("Calibration board: could not write {}", path);
      return false;
    }
    return true;
  }

  std::shared_ptr<const PhImage> image;
  if (sizing == PhCalibrationBoardSizing::Paper) {
    const float pixelsPerMillimetre = static_cast<float>(kPrintDpi) / 25.4f;
    const int pixels = static_cast<int>(
        std::lround(board.squareLength * 1000.0f * pixelsPerMillimetre));
    const auto drawn = server->drawBoard(board, pixels);
    if (drawn)
      image = phBoardOnPage(
          *drawn,
          static_cast<int>(std::lround(page.width * pixelsPerMillimetre)),
          static_cast<int>(std::lround(page.height * pixelsPerMillimetre)));
  } else {
    image = _impl->drawn();
  }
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

bool PhCalibrationBoardResource::screenPixelOfCorner(int id,
                                                     PhVector2f &pixel) const {
  if (getSizing() != PhCalibrationBoardSizing::Screen)
    return false;
  const PhCalibrationBoard board = getBoard();
  const int width = getScreenWidth();
  const int height = getScreenHeight();
  const int pixels = phScreenPixelsPerSquare(board, width, height);
  if (pixels <= 0 || id < 0 || id >= board.cornerCount())
    return false;
  const int across = board.squaresX - 1;
  // phBoardOnPage puts the board in the middle, by whole pixels.
  const int left = (width - board.squaresX * pixels) / 2;
  const int top = (height - board.squaresY * pixels) / 2;
  pixel =
      PhVector2f(static_cast<float>(left + (id % across + 1) * pixels) - 0.5f,
                 static_cast<float>(top + (id / across + 1) * pixels) - 0.5f);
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
  constexpr int kPaper = static_cast<int>(PhCalibrationBoardSizing::Paper);
  constexpr int kScreen = static_cast<int>(PhCalibrationBoardSizing::Screen);
  constexpr int kCustom = static_cast<int>(PhCalibrationBoardSizing::Custom);

  PhEnum<PhCalibrationBoardSizing>("CalibrationBoardSizing")
      .module("Resource")
      .value("Paper", PhCalibrationBoardSizing::Paper)
      .value("Screen", PhCalibrationBoardSizing::Screen)
      .value("Custom", PhCalibrationBoardSizing::Custom);

  PhType<PhCalibrationBoardResource>("CalibrationBoardResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "layout-board-split")
      .type_meta("label", std::string("Calibration Board"))
      .property("sizing", &PhCalibrationBoardResource::getSizing,
                &PhCalibrationBoardResource::setSizing)
      .meta(PhMeta::Description,
            "What the size of a square follows from: a sheet of paper, a "
            "screen, or lengths you type for a board you already have.")
      .property("squaresX", &PhCalibrationBoardResource::getSquaresX,
                &PhCalibrationBoardResource::setSquaresX)
      .meta(PhMeta::Min, 3)
      .property("squaresY", &PhCalibrationBoardResource::getSquaresY,
                &PhCalibrationBoardResource::setSquaresY)
      .meta(PhMeta::Min, 3)
      .property("paper", &PhCalibrationBoardResource::getPaper,
                &PhCalibrationBoardResource::setPaper)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kPaper)
      .property("landscape", &PhCalibrationBoardResource::getLandscape,
                &PhCalibrationBoardResource::setLandscape)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kPaper)
      .property("margin", &PhCalibrationBoardResource::getMargin,
                &PhCalibrationBoardResource::setMargin)
      .meta(PhMeta::Step, 1.0f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kPaper)
      .meta(PhMeta::Description,
            "Millimetres of white around the board. Printers cannot reach the "
            "edge of a sheet.")
      .property("screenWidth", &PhCalibrationBoardResource::getScreenWidth,
                &PhCalibrationBoardResource::setScreenWidth)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kScreen)
      .property("screenHeight", &PhCalibrationBoardResource::getScreenHeight,
                &PhCalibrationBoardResource::setScreenHeight)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kScreen)
      .property("screenWidthMm", &PhCalibrationBoardResource::getScreenWidthMm,
                &PhCalibrationBoardResource::setScreenWidthMm)
      .meta(PhMeta::Step, 1.0f)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kScreen)
      .meta(PhMeta::Description,
            "The width of the picture on the screen, in millimetres. Measure "
            "it: everything a calibration says about distance comes from it.")
      .property("squareLength", &PhCalibrationBoardResource::getSquareLength,
                &PhCalibrationBoardResource::setSquareLength)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "One square, in metres, as it actually measures. Everything a "
            "calibration says about distance comes from this number.")
      .property("markerLength", &PhCalibrationBoardResource::getMarkerLength,
                &PhCalibrationBoardResource::setMarkerLength)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .property("dictionary", &PhCalibrationBoardResource::getDictionary,
                &PhCalibrationBoardResource::setDictionary)
      .property("pixelsPerSquare",
                &PhCalibrationBoardResource::getPixelsPerSquare,
                &PhCalibrationBoardResource::setPixelsPerSquare)
      .meta(PhMeta::Min, 8)
      .meta(PhMeta::Max, 1024)
      .meta(PhMeta::EditorVisibleWhen, "drawnAtItsOwnPixels")
      .meta(PhMeta::Description, "How sharp the texture is.")
      .readonly_property("drawnAtItsOwnPixels",
                         [](const PhCalibrationBoardResource &r) {
                           return r.getSizing() !=
                                  PhCalibrationBoardSizing::Screen;
                         })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("exportPath", &PhCalibrationBoardResource::getExportPath,
                &PhCalibrationBoardResource::setExportPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "PDF (*.pdf);;PNG (*.png)")
      .meta(PhMeta::Description,
            "A PDF prints at its true size. A PNG of a sheet is at 300 dpi; of "
            "a screen, its pixels.")
      .readonly_property("status", &PhCalibrationBoardResource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("exportImage", &PhCalibrationBoardResource::exportImage)
      .meta(PhMeta::AssetAction, "Export")
      .meta(PhMeta::Description,
            "Writes the board to the export path, for printing or for a "
            "screen.");
}
