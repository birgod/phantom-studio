#include "resource/calibration/PhCalibrationBoardResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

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
  // The pattern, its counts and the dictionary; the lengths only count for
  // Custom.
  PhCalibrationBoard board = [] {
    PhCalibrationBoard start;
    start.columns = 10;
    start.rows = 7;
    return start;
  }();
  PhCalibrationBoardSizing sizing = PhCalibrationBoardSizing::Paper;
  PhPaperSize paper = PhPaperSize::A4;
  bool landscape = true;
  float margin = 10.0f;
  int screenWidth = 1920;
  int screenHeight = 1080;
  float screenWidthMm = 600.0f;
  int pixelsPerCell = 100;
  std::string exportPath;
  // Null until drawn, and again when the board changes.
  std::shared_ptr<const PhImage> image;
  std::atomic<bool> stale{true};
  std::atomic<bool> uploaded{false};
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
      pixels = pixelsPerCell;
      pageWidth = screenWidth;
      pageHeight = screenHeight;
    }
    auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
    if (how == PhCalibrationBoardSizing::Screen)
      pixels = phScreenPixelsPerCell(description, pageWidth, pageHeight);
    std::shared_ptr<const PhImage> picture =
        server && pixels > 0 ? server->drawBoard(description, pixels) : nullptr;
    // A whole screen, so shown across one it stays pixel for pixel.
    if (picture && how == PhCalibrationBoardSizing::Screen)
      picture = phBoardOnPage(*picture, pageWidth, pageHeight,
                              description.lightOnDark ? 0 : 255);
    std::lock_guard lock(mutex);
    // A provider that has not arrived yet is asked again next time.
    stale = !picture;
    uploaded = false;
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
PH_BOARD_SETTING(PhBoardPattern, getPattern, setPattern, board.pattern,
                 "pattern")
PH_BOARD_SETTING(bool, getLightOnDark, setLightOnDark, board.lightOnDark,
                 "lightOnDark")
PH_BOARD_SETTING(int, getColumns, setColumns, board.columns, "columns")
PH_BOARD_SETTING(int, getRows, setRows, board.rows, "rows")
PH_BOARD_SETTING(PhArucoDictionary, getDictionary, setDictionary,
                 board.dictionary, "dictionary")

#undef PH_BOARD_SETTING

// The lengths read as they stand, and what is typed is for Custom.
float PhCalibrationBoardResource::getSpacing() const {
  return getBoard().spacing;
}

void PhCalibrationBoardResource::setSpacing(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->board.spacing == metres)
      return;
    _impl->board.spacing = metres;
    _impl->stale = true;
  }
  notifyPropertyChanged("spacing");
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

float PhCalibrationBoardResource::getCircleDiameter() const {
  return getBoard().circleDiameter;
}

void PhCalibrationBoardResource::setCircleDiameter(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->board.circleDiameter == metres)
      return;
    _impl->board.circleDiameter = metres;
    _impl->stale = true;
  }
  notifyPropertyChanged("circleDiameter");
}

int PhCalibrationBoardResource::getPixelsPerCell() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pixelsPerCell;
}

void PhCalibrationBoardResource::setPixelsPerCell(int pixels) {
  pixels = std::clamp(pixels, 8, 1024);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->pixelsPerCell == pixels)
      return;
    _impl->pixelsPerCell = pixels;
    _impl->stale = true;
  }
  notifyPropertyChanged("pixelsPerCell");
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

PhDiagnostic PhCalibrationBoardResource::getStatus() const {
  const PhCalibrationBoard board = getBoard();
  const PhCalibrationBoardSizing sizing = getSizing();
  if (!board.isValid()) {
    if (board.columns == board.rows && board.pattern != PhBoardPattern::ChArUco)
      return PhDiagnostic::error(
          "This pattern looks the same turned a quarter when it is as many "
          "across as down, so nothing could tell its rows from its columns. "
          "Make the two different.");
    if (sizing != PhCalibrationBoardSizing::Custom)
      return PhDiagnostic::error(
          "This many do not fit, or the dictionary has too few markers for "
          "them.");
    return PhDiagnostic::error(
        board.pattern == PhBoardPattern::ChArUco
            ? "This board cannot exist: it needs at least 3 x 3 squares, a "
              "marker smaller than its square, and a dictionary with a "
              "marker for each white square."
            : "This board cannot exist: it needs at least 3 x 3, and "
              "circles smaller than the spacing.");
  }
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider())
    return PhDiagnostic::error(
        "Nothing here can draw it: enable the OpenCV plugin.");
  const float cell = board.spacing * 1000.0f;
  const bool squares = board.pattern == PhBoardPattern::ChArUco ||
                       board.pattern == PhBoardPattern::Chessboard;
  const std::string size = squares
                               ? std::format("Squares of {:.1f} mm", cell)
                               : std::format("Circles {:.1f} mm apart", cell);
  std::string status;
  if (sizing == PhCalibrationBoardSizing::Paper)
    status = std::format("{}, {} points. Print at 100%, then check with a "
                         "ruler.",
                         size, board.pointCount());
  else if (sizing == PhCalibrationBoardSizing::Screen)
    status = std::format(
        "{} ({} px if the width is right: check with a ruler), {} points.",
        size, phScreenPixelsPerCell(board, getScreenWidth(), getScreenHeight()),
        board.pointCount());
  else
    status = std::format("{}, {} points.", size, board.pointCount());
  if (!board.hasWayUp())
    status += " It looks the same upside down: good for a lens, but to place "
              "anything from it keep it the way up.";
  return PhDiagnostic::info(status);
}

bool PhCalibrationBoardResource::exportImage() {
  const std::string path =
      PhFilePath::toUtf8(PhFilePath::resolve(_impl->exportPath));
  if (path.empty()) {
    PH_LOG_WARN("Calibration board: choose where to export it first.");
    return false;
  }
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  const PhCalibrationBoard board = getBoard();
  const PhCalibrationBoardSizing sizing = getSizing();
  if (!server || !board.isValid()) {
    PH_LOG_WARN("Calibration board: {}", getStatus().message);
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
                        : getStatus().message);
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
        std::lround(board.spacing * 1000.0f * pixelsPerMillimetre));
    const auto drawn = server->drawBoard(board, pixels);
    if (drawn)
      image = phBoardOnPage(
          *drawn,
          static_cast<int>(std::lround(page.width * pixelsPerMillimetre)),
          static_cast<int>(std::lround(page.height * pixelsPerMillimetre)),
          board.lightOnDark ? 0 : 255);
  } else {
    image = _impl->drawn();
  }
  if (!image) {
    PH_LOG_WARN("Calibration board: {}", getStatus().message);
    return false;
  }
  if (!image->save(path.c_str())) {
    PH_LOG_WARN("Calibration board: could not write {}", path);
    return false;
  }
  return true;
}

bool PhCalibrationBoardResource::screenPixelOfPoint(int id,
                                                    PhVector2f &pixel) const {
  if (getSizing() != PhCalibrationBoardSizing::Screen)
    return false;
  const PhCalibrationBoard board = getBoard();
  const int width = getScreenWidth();
  const int height = getScreenHeight();
  const int pixels = phScreenPixelsPerCell(board, width, height);
  if (pixels <= 0 || id < 0 || id >= board.pointCount())
    return false;
  // phBoardOnPage puts the board in the middle, by whole pixels.
  const int left = (width - board.cellsAcross() * pixels) / 2;
  const int top = (height - board.cellsDown() * pixels) / 2;
  const PhVector2f cell = board.pointCell(id);
  pixel = PhVector2f(
      static_cast<float>(left) + cell.x() * static_cast<float>(pixels) - 0.5f,
      static_cast<float>(top) + cell.y() * static_cast<float>(pixels) - 0.5f);
  return true;
}

void PhCalibrationBoardResource::prepareGpuResources() {
  _impl->enabled = true;
  if (const auto image = _impl->drawn()) {
    uploadImageToGpu(*image);
    _impl->uploaded = true;
  }
}

void PhCalibrationBoardResource::update() {
  // Whoever else read the picture first has not put it on the GPU.
  if (_impl->enabled && (_impl->stale || !_impl->uploaded)) {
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
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "layout-board-split")
      .type_meta("label", std::string("Calibration Board"))
      .property("sizing", &PhCalibrationBoardResource::getSizing,
                &PhCalibrationBoardResource::setSizing)
      .meta(PhMeta::Description,
            "What the size of a cell follows from: a sheet of paper, a "
            "screen, or lengths you type for a board you already have.")
      .property("pattern", &PhCalibrationBoardResource::getPattern,
                &PhCalibrationBoardResource::setPattern)
      .meta(PhMeta::Description,
            "What is printed. ChArUco can be partly out of view, which gets "
            "the corners of a lens. The others have to be wholly in view.")
      .property("columns", &PhCalibrationBoardResource::getColumns,
                &PhCalibrationBoardResource::setColumns)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Description,
            "Squares across, or circles across. Not inner corners: a "
            "chessboard OpenCV calls 10 x 7 is 11 x 8 here.")
      .property("rows", &PhCalibrationBoardResource::getRows,
                &PhCalibrationBoardResource::setRows)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Description, "Squares down, or rows of circles.")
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
      .property("spacing", &PhCalibrationBoardResource::getSpacing,
                &PhCalibrationBoardResource::setSpacing)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::EditorVisibleWhen, "sizing")
      .meta(PhMeta::EditorVisibleEquals, kCustom)
      .meta(PhMeta::Description,
            "One square, or the distance between neighbouring rows of circles, "
            "in metres, as it actually measures. Everything a calibration says "
            "about distance comes from this number.")
      .property("markerLength", &PhCalibrationBoardResource::getMarkerLength,
                &PhCalibrationBoardResource::setMarkerLength)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::EditorVisibleWhen, "typesMarker")
      .readonly_property("typesMarker",
                         [](const PhCalibrationBoardResource &r) {
                           return r.getSizing() ==
                                      PhCalibrationBoardSizing::Custom &&
                                  r.getPattern() == PhBoardPattern::ChArUco;
                         })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("circleDiameter",
                &PhCalibrationBoardResource::getCircleDiameter,
                &PhCalibrationBoardResource::setCircleDiameter)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::EditorVisibleWhen, "typesCircle")
      .readonly_property(
          "typesCircle",
          [](const PhCalibrationBoardResource &r) {
            return r.getSizing() == PhCalibrationBoardSizing::Custom &&
                   (r.getPattern() == PhBoardPattern::Circles ||
                    r.getPattern() == PhBoardPattern::AsymmetricCircles);
          })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("lightOnDark", &PhCalibrationBoardResource::getLightOnDark,
                &PhCalibrationBoardResource::setLightOnDark)
      .meta(PhMeta::EditorVisibleWhen, "hasCircles")
      .meta(PhMeta::Description,
            "Light circles on dark, for a board a projector throws: it lights "
            "only what it has to.")
      .readonly_property("hasCircles",
                         [](const PhCalibrationBoardResource &r) {
                           return r.getPattern() == PhBoardPattern::Circles ||
                                  r.getPattern() ==
                                      PhBoardPattern::AsymmetricCircles;
                         })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("dictionary", &PhCalibrationBoardResource::getDictionary,
                &PhCalibrationBoardResource::setDictionary)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhBoardPattern::ChArUco))
      .property("pixelsPerCell", &PhCalibrationBoardResource::getPixelsPerCell,
                &PhCalibrationBoardResource::setPixelsPerCell)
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
