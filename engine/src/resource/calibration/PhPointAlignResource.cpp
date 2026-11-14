#include "PhPointAlignResource.hpp"
#include "PhReflection.hpp"
#include "PhTestPatternResource.hpp"
#include <algorithm>
#include <format>
#include <mutex>

namespace {

constexpr size_t kFewestPoints = 4;
constexpr size_t kFewestForLens = 6;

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

  PhRef<PhTestPatternResource> pattern;
};

PhPointAlignResource::PhPointAlignResource()
    : _impl(std::make_unique<Impl>()) {}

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
  }
  notifyPropertyChanged("cursor");
  show();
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
  }
  notifyPropertyChanged("points");
  show();
}

void PhPointAlignResource::addPoint() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->points.push_back(
        {_impl->cursorAnchor, _impl->cursorPosition, _impl->cursor});
    _impl->errors.clear();
    _impl->status = std::format("{} points.", _impl->points.size());
  }
  notifyPropertyChanged("points");
  notifyPropertyChanged("status");
  show();
}

void PhPointAlignResource::removeLastPoint() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->points.empty())
      return;
    _impl->points.pop_back();
    _impl->errors.clear();
    _impl->status = std::format("{} points.", _impl->points.size());
  }
  notifyPropertyChanged("points");
  notifyPropertyChanged("status");
  show();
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

PhRef<PhTestPatternResource> PhPointAlignResource::getPattern() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pattern;
}

void PhPointAlignResource::setPattern(PhRef<PhTestPatternResource> pattern) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->pattern.shared() == pattern.shared())
      return;
    _impl->pattern = std::move(pattern);
  }
  notifyPropertyChanged("pattern");
  show();
}

void PhPointAlignResource::show() {
  PhRef<PhTestPatternResource> pattern;
  PhVector2f cursor;
  std::vector<PhVector2f> marks;
  {
    std::lock_guard lock(_impl->mutex);
    pattern = _impl->pattern;
    cursor = _impl->cursor;
    for (const PhAlignPoint &point : _impl->points)
      marks.push_back(point.pixel);
  }
  // Outside the lock: the pattern tells whoever watches it.
  if (auto *shown = pattern.get()) {
    shown->setPattern(PhTestPatternKind::Crosshair);
    shown->setCursor(cursor);
    shown->setMarks(marks);
  }
}

PhVector2i PhPointAlignResource::getPictureSize() const {
  PhRef<PhTestPatternResource> pattern;
  PhVector2i size;
  {
    std::lock_guard lock(_impl->mutex);
    pattern = _impl->pattern;
    size = PhVector2i(_impl->width, _impl->height);
  }
  if (const auto *shown = pattern.get()) {
    const PhGrayCodeLayout area = shown->getLayout();
    return PhVector2i(area.width, area.height);
  }
  return size;
}

std::vector<PhWorkflowStep> PhPointAlignResource::getSteps() const {
  const size_t points = getPoints().size();
  const size_t enough = getSolveLens() ? kFewestForLens : kFewestPoints;
  return {
      {"setup",
       "Picture",
       "For a projector, the Test Pattern on its output that shows the "
       "crosshair; for a camera, the size of its picture.",
       phWorkflowState(true, true),
       {},
       {}},
      {"mark",
       "Mark Points",
       std::format("For each known place, choose it (a node, or a position), "
                   "move the cursor onto it and Add Point: {} or more{}.",
                   enough, getSolveLens() ? ", not all on one plane" : ""),
       phWorkflowState(true, points >= enough),
       {},
       {}},
      {"apply",
       "Apply",
       "Puts a camera or a projector where each place lands on its pixel; "
       "with Solve Lens, gives it the lens too.",
       phWorkflowState(points >= enough, false),
       "CameraComponent3d ProjectorComponent3d",
       {"PlaceFromPointsCommand"}},
  };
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
      .base_class<PhWorkflowResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Point Align"))
      .property("pattern", &PhPointAlignResource::getPattern,
                &PhPointAlignResource::setPattern)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The Test Pattern on the projector's output that shows the "
            "crosshair: it is set to Crosshair and follows the cursor. Empty "
            "for a camera.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("width", &PhPointAlignResource::getWidth,
                &PhPointAlignResource::setWidth)
      .meta(PhMeta::Description, "The width of the picture the pixels are of.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("height", &PhPointAlignResource::getHeight,
                &PhPointAlignResource::setHeight)
      .meta(PhMeta::Description, "The height of the picture the pixels are of.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("cursor", &PhPointAlignResource::getCursor,
                &PhPointAlignResource::setCursor)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The pixel to mark. The pattern shows it: through a projector, the "
            "crosshair lands on what it is aimed at.")
      .meta(PhMeta::WorkflowStep, "mark")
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
      .meta(PhMeta::WorkflowStep, "mark")
      .property("cursorPosition", &PhPointAlignResource::getCursorPosition,
                &PhPointAlignResource::setCursorPosition)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The place, in the scene, with no node.")
      .meta(PhMeta::WorkflowStep, "mark")
      .property("solveLens", &PhPointAlignResource::getSolveLens,
                &PhPointAlignResource::setSolveLens)
      .meta(PhMeta::Description,
            "Solve the lens as well as the place: a projector's throw and lens "
            "shift. Needs six points, not on one plane.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("points", &PhPointAlignResource::getPoints,
                &PhPointAlignResource::setPoints)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("pointList", &PhPointAlignResource::getPointList)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "mark")
      .method("addPoint", &PhPointAlignResource::addPoint)
      .meta(PhMeta::AssetAction, "Add Point")
      .meta(PhMeta::Description,
            "Takes the cursor as the pixel of the place set above.")
      .meta(PhMeta::WorkflowStep, "mark")
      .method("removeLastPoint", &PhPointAlignResource::removeLastPoint)
      .meta(PhMeta::AssetAction, "Remove Last Point")
      .meta(PhMeta::WorkflowStep, "mark")
      .method("clearPoints", &PhPointAlignResource::clearPoints)
      .meta(PhMeta::AssetAction, "Clear Points")
      .meta(PhMeta::WorkflowStep, "mark")
      .readonly_property("status", &PhPointAlignResource::getStatus)
      .meta(PhMeta::Transient, true);
}
