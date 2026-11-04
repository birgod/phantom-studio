#include "PhPointAlignResource.hpp"
#include "PhImage.hpp"
#include "PhImagePainter.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <format>
#include <mutex>

namespace {

const PhImagePainter::Colour kCursor{255, 255, 255};
const PhImagePainter::Colour kMarked{60, 220, 120};

} // namespace

struct PhPointAlignResource::Impl {
  mutable std::mutex mutex;
  int width = 1920;
  int height = 1080;
  PhVector2f cursor = PhVector2f(960.0f, 540.0f);
  std::string cursorAnchor;
  PhVector3f cursorPosition = PhVector3f::Zero();
  bool solveLens = false;
  std::vector<PhAlignPoint> points;
  std::vector<double> errors;
  std::string status = "Mark a pixel for each known place.";

  std::shared_ptr<const PhImage> image;
  bool stale = true;
  bool enabled = false;

  // The cursor across the whole picture, so it can be found from anywhere in a
  // dark room; what is marked as small crosses.
  std::shared_ptr<const PhImage> drawn() {
    std::lock_guard lock(mutex);
    if (image && !stale)
      return image;
    auto picture = std::make_shared<PhImage>(
        std::max(width, 1), std::max(height, 1), PhPixelFormat::RGBA8);
    std::fill_n(picture->data(), picture->totalBytes(), uint8_t{0});
    for (int i = 0; i < picture->width() * picture->height(); ++i)
      picture->data()[static_cast<size_t>(i) * 4 + 3] = 255;
    const PhImagePainter painter{picture->data(), picture->width(),
                                 picture->height()};
    for (const PhAlignPoint &point : points)
      painter.cross(point.pixel.x(), point.pixel.y(), 12, kMarked);
    const float x = cursor.x();
    const float y = cursor.y();
    painter.line(x, 0.0f, x, static_cast<float>(picture->height() - 1), 1,
                 kCursor);
    painter.line(0.0f, y, static_cast<float>(picture->width() - 1), y, 1,
                 kCursor);
    image = std::move(picture);
    stale = false;
    return image;
  }
};

PhPointAlignResource::PhPointAlignResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhPointAlignResource::~PhPointAlignResource() = default;

#define PH_ALIGN_PICTURE_SETTING(Type, Get, Set, member, property)             \
  Type PhPointAlignResource::Get() const {                                     \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhPointAlignResource::Set(Type value) {                                 \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
      _impl->stale = true;                                                     \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_ALIGN_PICTURE_SETTING(int, getWidth, setWidth, width, "width")
PH_ALIGN_PICTURE_SETTING(int, getHeight, setHeight, height, "height")
#undef PH_ALIGN_PICTURE_SETTING

PhVector2f PhPointAlignResource::getCursor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor;
}
void PhPointAlignResource::setCursor(const PhVector2f &pixel) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->cursor == pixel)
      return;
    _impl->cursor = pixel;
    _impl->stale = true;
  }
  notifyPropertyChanged("cursor");
}

const std::string &PhPointAlignResource::getCursorAnchor() const {
  return _impl->cursorAnchor;
}
void PhPointAlignResource::setCursorAnchor(const std::string &id) {
  if (_impl->cursorAnchor == id)
    return;
  _impl->cursorAnchor = id;
  notifyPropertyChanged("cursorAnchor");
}

PhVector3f PhPointAlignResource::getCursorPosition() const {
  return _impl->cursorPosition;
}
void PhPointAlignResource::setCursorPosition(const PhVector3f &position) {
  _impl->cursorPosition = position;
  notifyPropertyChanged("cursorPosition");
}

bool PhPointAlignResource::getSolveLens() const { return _impl->solveLens; }
void PhPointAlignResource::setSolveLens(bool solve) {
  if (_impl->solveLens == solve)
    return;
  _impl->solveLens = solve;
  notifyPropertyChanged("solveLens");
}

std::vector<PhAlignPoint> PhPointAlignResource::getPoints() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->points;
}
void PhPointAlignResource::setPoints(const std::vector<PhAlignPoint> &points) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->points = points;
    _impl->errors.clear();
    _impl->stale = true;
  }
  notifyPropertyChanged("points");
}

void PhPointAlignResource::addPoint() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->points.push_back(
        {_impl->cursorAnchor, _impl->cursorPosition, _impl->cursor});
    _impl->errors.clear();
    _impl->stale = true;
    _impl->status = std::format("{} points.", _impl->points.size());
  }
  notifyPropertyChanged("points");
  notifyPropertyChanged("status");
}

void PhPointAlignResource::removeLastPoint() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->points.empty())
      return;
    _impl->points.pop_back();
    _impl->errors.clear();
    _impl->stale = true;
    _impl->status = std::format("{} points.", _impl->points.size());
  }
  notifyPropertyChanged("points");
  notifyPropertyChanged("status");
}

void PhPointAlignResource::clearPoints() { setPoints({}); }

std::string PhPointAlignResource::getPointList() const {
  std::lock_guard lock(_impl->mutex);
  std::string list;
  for (size_t i = 0; i < _impl->points.size(); ++i) {
    const PhAlignPoint &p = _impl->points[i];
    list +=
        std::format("{}: ({:.1f}, {:.1f})", i + 1, p.pixel.x(), p.pixel.y());
    if (p.anchor.empty())
      list += std::format(" at ({:.3f}, {:.3f}, {:.3f})", p.position.x(),
                          p.position.y(), p.position.z());
    if (i < _impl->errors.size())
      list += std::format(", off by {:.2f} px", _impl->errors[i]);
    list += "\n";
  }
  return list;
}

std::string PhPointAlignResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

void PhPointAlignResource::report(const std::string &status,
                                  const std::vector<double> &errors) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->status = status;
    _impl->errors = errors;
  }
  notifyPropertyChanged("status");
}

void PhPointAlignResource::prepareGpuResources() {
  _impl->enabled = true;
  if (const auto image = _impl->drawn())
    uploadImageToGpu(*image);
}

void PhPointAlignResource::update() {
  if (!_impl->enabled)
    return;
  bool stale;
  {
    std::lock_guard lock(_impl->mutex);
    stale = _impl->stale;
  }
  if (stale) {
    markGpuDirty();
    prepareGpuResources();
  }
}

std::shared_ptr<const PhImage> PhPointAlignResource::acquireImage() const {
  return _impl->drawn();
}

PH_REGISTRATION {
  PhType<PhAlignPoint>("AlignPoint")
      .module("Calibration")
      .constructor<>()
      .property("anchor", &PhAlignPoint::anchor)
      .property("position", &PhAlignPoint::position)
      .property("pixel", &PhAlignPoint::pixel);

  PhType<PhPointAlignResource>("PointAlignResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Point Align"))
      .property("width", &PhPointAlignResource::getWidth,
                &PhPointAlignResource::setWidth)
      .meta(PhMeta::Description, "The width of the picture the pixels are of.")
      .property("height", &PhPointAlignResource::getHeight,
                &PhPointAlignResource::setHeight)
      .meta(PhMeta::Description, "The height of the picture the pixels are of.")
      .property("cursor", &PhPointAlignResource::getCursor,
                &PhPointAlignResource::setCursor)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The pixel to mark. This asset is a picture of it: shown through "
            "a projector, the crosshair lands on what it is aimed at.")
      .property(
          "cursorAnchor",
          [](const PhPointAlignResource &r) { return r.getCursorAnchor(); },
          [](PhPointAlignResource &r, const std::string &v) {
            r.setCursorAnchor(v);
          })
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The node that marks the place in the scene. With none, Cursor "
            "Position is the place.")
      .property("cursorPosition", &PhPointAlignResource::getCursorPosition,
                &PhPointAlignResource::setCursorPosition)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The place, in the scene, with no node.")
      .property("solveLens", &PhPointAlignResource::getSolveLens,
                &PhPointAlignResource::setSolveLens)
      .meta(PhMeta::Description,
            "Solve the lens as well as the place: a projector's throw and lens "
            "shift. Needs six points, not on one plane.")
      .property("points", &PhPointAlignResource::getPoints,
                &PhPointAlignResource::setPoints)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("pointList", &PhPointAlignResource::getPointList)
      .meta(PhMeta::Transient, true)
      .method("addPoint", &PhPointAlignResource::addPoint)
      .meta(PhMeta::AssetAction, "Add Point")
      .meta(PhMeta::Description,
            "Takes the cursor as the pixel of the place set above.")
      .method("removeLastPoint", &PhPointAlignResource::removeLastPoint)
      .meta(PhMeta::AssetAction, "Remove Last Point")
      .method("clearPoints", &PhPointAlignResource::clearPoints)
      .meta(PhMeta::AssetAction, "Clear Points")
      .readonly_property("status", &PhPointAlignResource::getStatus)
      .meta(PhMeta::Transient, true);
}
