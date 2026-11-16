#include "resource/calibration/PhLensResource.hpp"

#include "reflection/PhReflection.hpp"

#include <cmath>
#include <format>
#include <mutex>
#include <numbers>
#include <set>

struct PhLensResource::Impl {
  mutable std::mutex mutex;
  PhLensTable table;
};

PhLensResource::PhLensResource() : _impl(std::make_unique<Impl>()) {}
PhLensResource::~PhLensResource() = default;

PhLensTable PhLensResource::getTable() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->table;
}

void PhLensResource::setTable(const PhLensTable &table) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->table = table;
  }
  incrementVersion();
  notifyPropertyChanged();
}

PhLensState PhLensResource::evaluate(float zoom, float focus,
                                     float iris) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->table.evaluate(zoom, focus, iris);
}

PhCameraIntrinsics PhLensResource::intrinsicsAt(float zoom, float focus) const {
  return evaluate(zoom, focus, 0.0f).intrinsics;
}

#define PH_LENS_FIELD(Type, Getter, Setter, read, write, name)                 \
  Type PhLensResource::Getter() const {                                        \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->table.read();                                                \
  }                                                                            \
  void PhLensResource::Setter(const Type &value) {                             \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->table.write(value);                                               \
    }                                                                          \
    incrementVersion();                                                        \
    notifyPropertyChanged(name);                                               \
  }

PH_LENS_FIELD(std::vector<PhLensPoint>, getPoints, setPoints, points, setPoints,
              "points")
PH_LENS_FIELD(std::vector<PhLensCurvePoint>, getFocusDistances,
              setFocusDistances, focusDistances, setFocusDistances,
              "focusDistances")
PH_LENS_FIELD(std::vector<PhLensCurvePoint>, getApertures, setApertures,
              apertures, setApertures, "apertures")

#undef PH_LENS_FIELD

int PhLensResource::getWidth() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->table.width();
}

void PhLensResource::setWidth(int width) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->table.setFrame(width, _impl->table.height());
  }
  incrementVersion();
  notifyPropertyChanged("width");
}

int PhLensResource::getHeight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->table.height();
}

void PhLensResource::setHeight(int height) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->table.setFrame(_impl->table.width(), height);
  }
  incrementVersion();
  notifyPropertyChanged("height");
}

PhLensDistortion PhLensResource::getDistortion() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->table.distortion();
}

void PhLensResource::setDistortion(PhLensDistortion model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->table.setDistortion(model);
  }
  incrementVersion();
  notifyPropertyChanged("distortion");
}

bool PhLensResource::addMeasurement(float zoom, float focus,
                                    const PhCameraIntrinsics &intrinsics,
                                    float nodalOffset) {
  if (!intrinsics.isValid())
    return false;
  {
    std::lock_guard lock(_impl->mutex);
    PhLensTable &table = _impl->table;
    if (table.points().empty()) {
      table.setFrame(intrinsics.width, intrinsics.height);
      table.setDistortion(intrinsics.distortion);
    } else if (table.distortion() != intrinsics.distortion) {
      return false;
    }
    const PhCameraIntrinsics k =
        intrinsics.resized(table.width(), table.height());
    PhLensPoint point;
    point.zoom = zoom;
    point.focus = focus;
    point.fx = k.fx;
    point.fy = k.fy;
    point.cx = k.cx;
    point.cy = k.cy;
    point.coeffs.assign(k.coeffs.begin(), k.coeffs.end());
    point.nodalOffset = nodalOffset;
    table.addPoint(point);
  }
  incrementVersion();
  notifyPropertyChanged("points");
  return true;
}

int PhLensResource::getPointCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->table.points().size());
}

PhDiagnostic PhLensResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  const auto &points = _impl->table.points();
  if (points.empty())
    return PhDiagnostic::info(
        "Nothing measured yet. A Lens Calibrator adds to this.");
  std::set<float> zooms, focuses;
  float narrowest = 1e9f, widest = 0.0f;
  for (const PhLensPoint &point : points) {
    zooms.insert(point.zoom);
    focuses.insert(point.focus);
    if (point.fy <= 0.0f)
      continue;
    const float fov =
        2.0f *
        std::atan(0.5f * static_cast<float>(_impl->table.height()) / point.fy) *
        180.0f / std::numbers::pi_v<float>;
    narrowest = std::min(narrowest, fov);
    widest = std::max(widest, fov);
  }
  return PhDiagnostic::ok(std::format(
      "{} points: {} zoom, {} focus. {:.1f} to {:.1f} degrees "
      "high.",
      points.size(), zooms.size(), focuses.size(), widest, narrowest));
}

PH_REGISTRATION {
  PhType<PhLensResource>("LensResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Lens"))
      .property("width", &PhLensResource::getWidth, &PhLensResource::setWidth)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "The picture the points were measured on, in pixels.")
      .property("height", &PhLensResource::getHeight,
                &PhLensResource::setHeight)
      .meta(PhMeta::Min, 1)
      .property("distortion", &PhLensResource::getDistortion,
                &PhLensResource::setDistortion)
      .property("points", &PhLensResource::getPoints,
                &PhLensResource::setPoints)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "What it was measured to do: at a zoom and focus (0 to 1 along "
            "their rings), fx fy cx cy in pixels, coeffs in the order of "
            "OpenCV's, and nodalOffset, metres forward of the camera's node "
            "that the picture is seen from.")
      .property("focusDistances", &PhLensResource::getFocusDistances,
                &PhLensResource::setFocusDistances)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Where it focuses, in metres, at positions of the focus ring.")
      .property("apertures", &PhLensResource::getApertures,
                &PhLensResource::setApertures)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "The f-number at positions of the iris ring.")
      .readonly_property("status", &PhLensResource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("intrinsicsAt", &PhLensResource::intrinsicsAt)
      .params({"zoom", "focus"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "What the lens does at this zoom and focus.")
      .method("addMeasurement", &PhLensResource::addMeasurement)
      .params({"zoom", "focus", "intrinsics"});
}
