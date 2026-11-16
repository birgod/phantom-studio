#include "resource/calibration/PhTestPatternResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhImagePainter.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>

namespace {

// Circles reaching the very edges of the area, so the outermost ones show where
// it ends: the first and last of a row touch its sides.
void drawCircles(PhImage &image, const PhGrayCodeLayout &area, int columns,
                 int rows, float diameter, bool darkOnLight) {
  const float radius = 0.5f * diameter;
  const float stepX = columns > 1 ? (area.width - diameter) / (columns - 1) : 0;
  const float stepY = rows > 1 ? (area.height - diameter) / (rows - 1) : 0;
  const int reach = static_cast<int>(std::ceil(radius)) + 1;
  const int width = image.width();
  uint8_t *pixels = image.data();
  const uint8_t ground = darkOnLight ? 255 : 0;
  const auto put = [&](int x, int y, uint8_t value) {
    uint8_t *p = pixels + (static_cast<size_t>(y) * width + x) * 4;
    p[0] = p[1] = p[2] = value;
    p[3] = 255;
  };
  for (int y = 0; y < area.height; ++y)
    for (int x = 0; x < area.width; ++x)
      put(area.left + x, area.top + y, ground);
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column < columns; ++column) {
      const float cx = radius + stepX * column - 0.5f;
      const float cy = radius + stepY * row - 0.5f;
      for (int y = std::max(0, static_cast<int>(cy) - reach);
           y <= std::min(area.height - 1, static_cast<int>(cy) + reach); ++y)
        for (int x = std::max(0, static_cast<int>(cx) - reach);
             x <= std::min(area.width - 1, static_cast<int>(cx) + reach); ++x) {
          const float inside = std::clamp(
              radius - std::hypot(x - cx, y - cy) + 0.5f, 0.0f, 1.0f);
          if (inside > 0.0f)
            put(area.left + x, area.top + y,
                static_cast<uint8_t>(std::lround(
                    darkOnLight ? 255.0f * (1.0f - inside) : 255.0f * inside)));
        }
    }
}

void fillArea(PhImage &image, const PhGrayCodeLayout &area,
              const PhColor &color) {
  const auto level = [](float value) {
    return static_cast<uint8_t>(
        std::lround(255.0f * std::clamp(value, 0.0f, 1.0f)));
  };
  const uint8_t rgb[3] = {level(color.r), level(color.g), level(color.b)};
  const int width = image.width();
  for (int y = 0; y < area.height; ++y)
    for (int x = 0; x < area.width; ++x) {
      uint8_t *p =
          image.data() +
          (static_cast<size_t>(area.top + y) * width + area.left + x) * 4;
      p[0] = rgb[0];
      p[1] = rgb[1];
      p[2] = rgb[2];
      p[3] = 255;
    }
}

// The cursor across the whole area, so it can be found from anywhere in a dark
// room; each mark a small cross.
void drawCrosshair(PhImage &image, const PhGrayCodeLayout &area,
                   const PhVector2f &cursor,
                   const std::vector<PhVector2f> &marks) {
  const PhImagePainter painter{image.data(), image.width(), image.height()};
  const PhImagePainter::Colour cursorColour{255, 255, 255};
  const PhImagePainter::Colour markColour{60, 220, 120};
  const float left = static_cast<float>(area.left);
  const float top = static_cast<float>(area.top);
  for (const PhVector2f &mark : marks)
    painter.cross(left + mark.x(), top + mark.y(), 12, markColour);
  const float x = left + cursor.x();
  const float y = top + cursor.y();
  painter.line(x, top, x, top + static_cast<float>(area.height - 1), 1,
               cursorColour);
  painter.line(left, y, left + static_cast<float>(area.width - 1), y, 1,
               cursorColour);
}

} // namespace

struct PhTestPatternResource::Impl {
  mutable std::mutex mutex;
  PhTestPatternKind pattern = PhTestPatternKind::Black;
  PhTestPatternArea area = PhTestPatternArea::All;
  int width = 1920;
  int height = 1080;
  int step = 0;
  int circleColumns = 20;
  int circleRows = 15;
  float circleDiameter = 25.0f;
  bool darkOnLight = false;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  PhVector2f cursor = PhVector2f(960.0f, 540.0f);
  std::vector<PhVector2f> marks;
  std::shared_ptr<const PhImage> image;
  std::atomic<bool> stale{true};
  std::atomic<bool> uploaded{false};
  std::atomic<bool> enabled{false};

  // Called with `mutex` held.
  PhGrayCodeLayout layout() const {
    PhGrayCodeLayout out;
    out.pictureWidth = width;
    out.pictureHeight = height;
    if (area == PhTestPatternArea::All) {
      out.width = width;
      out.height = height;
      return out;
    }
    out.width = width / 2;
    out.height = height / 2;
    if (area == PhTestPatternArea::TopRight ||
        area == PhTestPatternArea::BottomRight)
      out.left = out.width;
    if (area == PhTestPatternArea::BottomLeft ||
        area == PhTestPatternArea::BottomRight)
      out.top = out.height;
    return out;
  }

  std::shared_ptr<const PhImage> drawn() {
    std::lock_guard lock(mutex);
    if (image && !stale)
      return image;
    const PhGrayCodeLayout where = layout();
    std::shared_ptr<PhImage> picture;
    switch (pattern) {
    case PhTestPatternKind::Black:
      picture = phDrawGrayCode(where, 0);
      break;
    case PhTestPatternKind::White:
      picture = phDrawGrayCode(where, 1);
      break;
    case PhTestPatternKind::GrayCode:
      picture = phDrawGrayCode(where, step);
      break;
    case PhTestPatternKind::CircleGrid:
      picture = phDrawGrayCode(where, 0);
      if (picture)
        drawCircles(*picture, where, circleColumns, circleRows, circleDiameter,
                    darkOnLight);
      break;
    case PhTestPatternKind::Color:
      picture = phDrawGrayCode(where, 0);
      if (picture)
        fillArea(*picture, where, color);
      break;
    case PhTestPatternKind::Crosshair:
      picture = phDrawGrayCode(where, 0);
      if (picture)
        drawCrosshair(*picture, where, cursor, marks);
      break;
    }
    image = picture;
    stale = false;
    uploaded = false;
    return image;
  }
};

PhTestPatternResource::PhTestPatternResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {
  setMinFilter(PhTextureFilter::Nearest);
  setMagFilter(PhTextureFilter::Nearest);
}

PhTestPatternResource::~PhTestPatternResource() = default;

#define PH_PATTERN_SETTING(Type, Getter, Setter, member, name)                 \
  Type PhTestPatternResource::Getter() const {                                 \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhTestPatternResource::Setter(Type value) {                             \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
      _impl->stale = true;                                                     \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_PATTERN_SETTING(PhTestPatternKind, getPattern, setPattern, pattern,
                   "pattern")
PH_PATTERN_SETTING(PhTestPatternArea, getArea, setArea, area, "area")
PH_PATTERN_SETTING(bool, getDarkOnLight, setDarkOnLight, darkOnLight,
                   "darkOnLight")

#undef PH_PATTERN_SETTING

PhColor PhTestPatternResource::getColor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->color;
}

void PhTestPatternResource::setColor(const PhColor &color) {
  {
    std::lock_guard lock(_impl->mutex);
    const PhColor &now = _impl->color;
    if (now.r == color.r && now.g == color.g && now.b == color.b)
      return;
    _impl->color = PhColor(color.r, color.g, color.b, 1.0f);
    _impl->stale = true;
  }
  notifyPropertyChanged("color");
}

PhVector2f PhTestPatternResource::getCursor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor;
}

void PhTestPatternResource::setCursor(const PhVector2f &pixel) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->cursor == pixel)
      return;
    _impl->cursor = pixel;
    _impl->stale = true;
  }
  notifyPropertyChanged("cursor");
}

std::vector<PhVector2f> PhTestPatternResource::getMarks() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->marks;
}

void PhTestPatternResource::setMarks(const std::vector<PhVector2f> &pixels) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->marks == pixels)
      return;
    _impl->marks = pixels;
    _impl->stale = true;
  }
  notifyPropertyChanged("marks");
}

// A setting clamped before it is compared.
#define PH_PATTERN_LIMITED(Type, Getter, Setter, member, name, least)          \
  Type PhTestPatternResource::Getter() const {                                 \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhTestPatternResource::Setter(Type value) {                             \
    value = std::max<Type>(value, least);                                      \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
      _impl->stale = true;                                                     \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_PATTERN_LIMITED(int, getWidth, setWidth, width, "width", 2)
PH_PATTERN_LIMITED(int, getHeight, setHeight, height, "height", 2)
PH_PATTERN_LIMITED(int, getCircleColumns, setCircleColumns, circleColumns,
                   "circleColumns", 1)
PH_PATTERN_LIMITED(int, getCircleRows, setCircleRows, circleRows, "circleRows",
                   1)
PH_PATTERN_LIMITED(float, getCircleDiameter, setCircleDiameter, circleDiameter,
                   "circleDiameter", 1.0f)

#undef PH_PATTERN_LIMITED

int PhTestPatternResource::getStep() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->step;
}

void PhTestPatternResource::setStep(int step) {
  {
    std::lock_guard lock(_impl->mutex);
    step = std::clamp(step, 0, _impl->layout().stepCount() - 1);
    if (_impl->step == step)
      return;
    _impl->step = step;
    _impl->stale = true;
  }
  notifyPropertyChanged("step");
}

int PhTestPatternResource::getStepCount() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->layout().stepCount();
}

void PhTestPatternResource::next() {
  const PhTestPatternKind kind = getPattern();
  if (kind == PhTestPatternKind::GrayCode && getStep() + 1 < getStepCount()) {
    setStep(getStep() + 1);
    return;
  }
  constexpr int kKinds = static_cast<int>(PhTestPatternKind::Color) + 1;
  const int following = (static_cast<int>(kind) + 1) % kKinds;
  setPattern(static_cast<PhTestPatternKind>(following));
  setStep(0);
}

void PhTestPatternResource::previous() {
  const PhTestPatternKind kind = getPattern();
  if (kind == PhTestPatternKind::GrayCode && getStep() > 0) {
    setStep(getStep() - 1);
    return;
  }
  constexpr int kKinds = static_cast<int>(PhTestPatternKind::Color) + 1;
  const auto before = static_cast<PhTestPatternKind>(
      (static_cast<int>(kind) + kKinds - 1) % kKinds);
  setPattern(before);
  setStep(before == PhTestPatternKind::GrayCode ? getStepCount() - 1 : 0);
}

PhGrayCodeLayout PhTestPatternResource::getLayout() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->layout();
}

PhDiagnostic PhTestPatternResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  const std::string size = std::format("{} x {}", _impl->width, _impl->height);
  if (_impl->pattern != PhTestPatternKind::GrayCode)
    return PhDiagnostic::info(
        size + ". Show it on a canvas of this size, or the pixels are not "
               "the projector's.");
  const PhGrayCodeLayout where = _impl->layout();
  const PhGrayCodeStep step = where.step(_impl->step);
  const char *what = step.kind == PhGrayCodeStepKind::Black    ? "black"
                     : step.kind == PhGrayCodeStepKind::White  ? "white"
                     : step.kind == PhGrayCodeStepKind::Column ? "column bit"
                                                               : "row bit";
  return PhDiagnostic::info(
      step.kind == PhGrayCodeStepKind::Black ||
              step.kind == PhGrayCodeStepKind::White
          ? std::format("{}: step {} of {}: {}.", size, _impl->step + 1,
                        where.stepCount(), what)
          : std::format("{}: step {} of {}: {} {}{}.", size, _impl->step + 1,
                        where.stepCount(), what, step.bit,
                        step.inverted ? ", inverted" : ""));
}

void PhTestPatternResource::prepareGpuResources() {
  _impl->enabled = true;
  if (const auto image = _impl->drawn()) {
    uploadImageToGpu(*image);
    _impl->uploaded = true;
  }
}

void PhTestPatternResource::update() {
  // Whoever else read the picture first has not put it on the GPU.
  if (_impl->enabled && (_impl->stale || !_impl->uploaded)) {
    markGpuDirty();
    prepareGpuResources();
  }
}

std::shared_ptr<const PhImage> PhTestPatternResource::acquireImage() const {
  return _impl->drawn();
}

PH_REGISTRATION {
  constexpr int kGrayCode = static_cast<int>(PhTestPatternKind::GrayCode);
  constexpr int kCircles = static_cast<int>(PhTestPatternKind::CircleGrid);
  constexpr int kColor = static_cast<int>(PhTestPatternKind::Color);
  constexpr int kCrosshair = static_cast<int>(PhTestPatternKind::Crosshair);

  PhEnum<PhTestPatternKind>("TestPatternKind")
      .module("Resource")
      .value("Black", PhTestPatternKind::Black)
      .value("White", PhTestPatternKind::White)
      .value("GrayCode", PhTestPatternKind::GrayCode)
      .value("CircleGrid", PhTestPatternKind::CircleGrid)
      .value("Color", PhTestPatternKind::Color)
      .value("Crosshair", PhTestPatternKind::Crosshair);

  PhEnum<PhTestPatternArea>("TestPatternArea")
      .module("Resource")
      .value("All", PhTestPatternArea::All)
      .value("TopLeft", PhTestPatternArea::TopLeft)
      .value("TopRight", PhTestPatternArea::TopRight)
      .value("BottomLeft", PhTestPatternArea::BottomLeft)
      .value("BottomRight", PhTestPatternArea::BottomRight);

  PhType<PhTestPatternResource>("TestPatternResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "grid-dots")
      .type_meta("label", std::string("Test Pattern"))
      .property("pattern", &PhTestPatternResource::getPattern,
                &PhTestPatternResource::setPattern)
      .property("area", &PhTestPatternResource::getArea,
                &PhTestPatternResource::setArea)
      .meta(PhMeta::Description,
            "Which part of the picture shows it, the rest black. For an output "
            "that feeds several projectors, a part of its picture to each.")
      .property("width", &PhTestPatternResource::getWidth,
                &PhTestPatternResource::setWidth)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Description,
            "The projector's pixels across. Show it on a canvas of this size.")
      .property("height", &PhTestPatternResource::getHeight,
                &PhTestPatternResource::setHeight)
      .meta(PhMeta::Min, 2)
      .property("step", &PhTestPatternResource::getStep,
                &PhTestPatternResource::setStep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kGrayCode)
      .meta(PhMeta::Description,
            "Which picture of the sequence: black, white, then each bit of the "
            "columns and the rows and its inverse. A Structured Light asset "
            "drives this by itself.")
      .readonly_property("stepCount", &PhTestPatternResource::getStepCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kGrayCode)
      .property("circleColumns", &PhTestPatternResource::getCircleColumns,
                &PhTestPatternResource::setCircleColumns)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kCircles)
      .property("circleRows", &PhTestPatternResource::getCircleRows,
                &PhTestPatternResource::setCircleRows)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kCircles)
      .property("circleDiameter", &PhTestPatternResource::getCircleDiameter,
                &PhTestPatternResource::setCircleDiameter)
      .meta(PhMeta::Step, 1.0f)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kCircles)
      .meta(PhMeta::Description, "In the projector's pixels.")
      .property("darkOnLight", &PhTestPatternResource::getDarkOnLight,
                &PhTestPatternResource::setDarkOnLight)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kCircles)
      .property("color", &PhTestPatternResource::getColor,
                &PhTestPatternResource::setColor)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kColor)
      .meta(PhMeta::Description,
            "The colour shown, as the projector is sent it. A Projector Color "
            "Calibrator drives this by itself.")
      .readonly_property("status", &PhTestPatternResource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("next", &PhTestPatternResource::next)
      .meta(PhMeta::AssetAction, "Next")
      .method("previous", &PhTestPatternResource::previous)
      .meta(PhMeta::AssetAction, "Previous")
      .property("cursor", &PhTestPatternResource::getCursor,
                &PhTestPatternResource::setCursor)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, kCrosshair)
      .meta(PhMeta::Description,
            "Where Crosshair crosses, in the area's pixels. A Point Align that "
            "shows this pattern moves it.")
      .property("marks", &PhTestPatternResource::getMarks,
                &PhTestPatternResource::setMarks)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false);
}
