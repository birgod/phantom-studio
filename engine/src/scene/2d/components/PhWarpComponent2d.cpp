#include "PhWarpComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhReflection.hpp"
#include "PhShape2d.hpp"
#include "PhStructuredLightResource.hpp"

struct PhWarpComponent2d::Impl {
  PhWarp2d warp;
  PhSharedRef<PhStructuredLightResource> scanner;
  PhVector4f scanRegion = PhVector4f::Zero();
  PhWarpScanFit scanFit = PhWarpScanFit::CameraView;
  PhShape2d shape; // cached warp mesh (PosUV)
  bool meshDirty = true;
  uint64_t revision = 0;

  void rebuild() {
    warp.ensureConsistent();
    PhWarpMesh mesh = warp.buildMesh();
    shape.layout = PhVertexLayout2d::PosUV;
    shape.vertices.clear();
    shape.vertices.reserve(mesh.positions.size() * 4);
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
      const PhVector2f &p = mesh.positions[i];
      const PhVector2f &uv = mesh.uvs[i];
      // Base V inverted (SDL3 GPU V=0 at bottom), matching the default rect.
      shape.vertices.push_back(p.x());
      shape.vertices.push_back(p.y());
      shape.vertices.push_back(uv.x());
      shape.vertices.push_back(1.0f - uv.y());
    }
    shape.indices = mesh.indices;
    shape.revision = ++revision;
    meshDirty = false;
  }
};

PhWarpComponent2d::PhWarpComponent2d() : _impl(std::make_unique<Impl>()) {}
PhWarpComponent2d::~PhWarpComponent2d() = default;

const PhWarp2d &PhWarpComponent2d::warp() const { return _impl->warp; }
PhWarp2d PhWarpComponent2d::getWarp() const { return _impl->warp; }
void PhWarpComponent2d::setWarp(PhWarp2d warp) {
  _impl->warp = std::move(warp);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

void PhWarpComponent2d::setWarpMode(PhWarpMode mode) {
  _impl->warp.setMode(mode);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpComponent2d::setWarpGrid(int cols, int rows) {
  _impl->warp.setGrid(cols, rows);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpComponent2d::setWarpInterpolation(PhSplineInterpolation interp) {
  _impl->warp.setInterpolation(interp);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpComponent2d::setControlPoint(int col, int row, const PhVector2f &p) {
  _impl->warp.setControlPoint(col, row, p);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

PhWarpMode PhWarpComponent2d::getWarpMode() const { return _impl->warp.mode(); }
PhSplineInterpolation PhWarpComponent2d::getWarpInterpolation() const {
  return _impl->warp.interpolation();
}
PhVector2i PhWarpComponent2d::getGrid() const { return _impl->warp.grid(); }
void PhWarpComponent2d::setGrid(const PhVector2i &grid) {
  setWarpGrid(grid.x(), grid.y());
}
int PhWarpComponent2d::getTessellation() const {
  return _impl->warp.tessellation();
}
void PhWarpComponent2d::setTessellation(int tessellation) {
  if (_impl->warp.tessellation() == tessellation)
    return;
  _impl->warp.setTessellation(tessellation);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

PhSharedRef<PhStructuredLightResource>
PhWarpComponent2d::getStructuredLight() const {
  return _impl->scanner;
}

void PhWarpComponent2d::setStructuredLight(
    PhSharedRef<PhStructuredLightResource> scanner) {
  if (_impl->scanner.shared() == scanner.shared())
    return;
  _impl->scanner = std::move(scanner);
  notifyPropertyChanged("structuredLight");
}

PhVector4f PhWarpComponent2d::getScanRegion() const {
  return _impl->scanRegion;
}

void PhWarpComponent2d::setScanRegion(const PhVector4f &region) {
  _impl->scanRegion = region;
  notifyPropertyChanged("scanRegion");
}

PhWarpScanFit PhWarpComponent2d::getScanFit() const { return _impl->scanFit; }

void PhWarpComponent2d::setScanFit(PhWarpScanFit fit) {
  if (_impl->scanFit == fit)
    return;
  _impl->scanFit = fit;
  notifyPropertyChanged("scanFit");
}

const PhShape2d *PhWarpComponent2d::shape() const { return &_impl->shape; }

void PhWarpComponent2d::onUpdateContent() {
  if (_impl->meshDirty)
    _impl->rebuild();
}

void PhWarpComponent2d::onLoad() { _impl->warp.ensureConsistent(); }
void PhWarpComponent2d::onStart() { _impl->meshDirty = true; }

PH_REGISTRATION {
  PhEnum<PhWarpScanFit>("WarpScanFit")
      .module("Scene2d")
      .value("CameraView", PhWarpScanFit::CameraView)
      .value("ModelUv", PhWarpScanFit::ModelUv);

  PhType<PhWarpComponent2d>("WarpComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Warp")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhShapeProvider2d::Role))
      .type_meta(PhMeta::EditComponent, "WarpEditComponent2d")
      .type_meta(PhMeta::ComponentCommands, "FitWarpToScanCommand")
      // Flat warp settings shown in the inspector (enum dropdowns / ints). The
      // data lives in the `warp` object below, so these are not serialized.
      .property("warpMode", &PhWarpComponent2d::getWarpMode,
                &PhWarpComponent2d::setWarpMode)
      .meta(PhMeta::Transient, true)
      // Both belong to the spline surface: a keystone is a homography through
      // the four corners, so it reads neither the interpolation nor anything
      // the grid holds beyond those corners -- which is why switching to it
      // collapses the grid to 2x2.
      .property("interpolation", &PhWarpComponent2d::getWarpInterpolation,
                &PhWarpComponent2d::setWarpInterpolation)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "warpMode")
      .meta(PhMeta::EditorVisibleEquals, static_cast<int>(PhWarpMode::Warp))
      .property("grid", &PhWarpComponent2d::getGrid,
                &PhWarpComponent2d::setGrid)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "warpMode")
      .meta(PhMeta::EditorVisibleEquals, static_cast<int>(PhWarpMode::Warp))
      // Stays: buildMesh() subdivides in both modes, and a keystone needs it
      // most -- a homography is projective, so too few vertices interpolate the
      // perspective wrongly.
      .property("tessellation", &PhWarpComponent2d::getTessellation,
                &PhWarpComponent2d::setTessellation)
      .meta(PhMeta::Transient, true)
      // The stored value. Edited through the flat rows above and the viewport
      // handles; a value object has no editor of its own, so showing it would
      // be an empty row.
      .property("warp", &PhWarpComponent2d::getWarp,
                &PhWarpComponent2d::setWarp)
      .meta(PhMeta::EditorVisible, false)
      .property("structuredLight", &PhWarpComponent2d::getStructuredLight,
                &PhWarpComponent2d::setStructuredLight)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A scan of the projector this layer goes out through, which Fit "
            "Warp To Scan fits it to: seen from where the camera was, the "
            "picture is then flat and square whatever it falls on.")
      .property("scanFit", &PhWarpComponent2d::getScanFit,
                &PhWarpComponent2d::setScanFit)
      .meta(PhMeta::Description,
            "CameraView: right from where the camera was. ModelUv: the picture "
            "lies on the model by its texture coordinates, right from "
            "anywhere; bake the scan on the projector's card first.")
      .property("scanRegion", &PhWarpComponent2d::getScanRegion,
                &PhWarpComponent2d::setScanRegion)
      .meta(PhMeta::Description,
            "Which part of the camera's picture this picture should fill: x, "
            "y, width, height in its pixels. Empty is all that the scan "
            "found.");
}
