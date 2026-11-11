#include "PhWarpLayerComponent.hpp"
#include "PhComponentRules.hpp"
#include "PhReflection.hpp"
#include "PhShape2d.hpp"
#include "PhStructuredLightResource.hpp"

struct PhWarpLayerComponent::Impl {
  PhWarp2d warp;
  PhRef<PhStructuredLightResource> scanner;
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

PhWarpLayerComponent::PhWarpLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhWarpLayerComponent::~PhWarpLayerComponent() = default;

const PhWarp2d &PhWarpLayerComponent::warp() const { return _impl->warp; }
PhWarp2d PhWarpLayerComponent::getWarp() const { return _impl->warp; }
void PhWarpLayerComponent::setWarp(PhWarp2d warp) {
  _impl->warp = std::move(warp);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

void PhWarpLayerComponent::setWarpMode(PhWarpMode mode) {
  _impl->warp.setMode(mode);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpLayerComponent::setWarpGrid(int cols, int rows) {
  _impl->warp.setGrid(cols, rows);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpLayerComponent::setWarpInterpolation(PhSplineInterpolation interp) {
  _impl->warp.setInterpolation(interp);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpLayerComponent::setControlPoint(int col, int row,
                                           const PhVector2f &p) {
  _impl->warp.setControlPoint(col, row, p);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

PhWarpMode PhWarpLayerComponent::getWarpMode() const {
  return _impl->warp.mode();
}
PhSplineInterpolation PhWarpLayerComponent::getWarpInterpolation() const {
  return _impl->warp.interpolation();
}
PhVector2i PhWarpLayerComponent::getGrid() const { return _impl->warp.grid(); }
void PhWarpLayerComponent::setGrid(const PhVector2i &grid) {
  setWarpGrid(grid.x(), grid.y());
}
int PhWarpLayerComponent::getTessellation() const {
  return _impl->warp.tessellation();
}
void PhWarpLayerComponent::setTessellation(int tessellation) {
  if (_impl->warp.tessellation() == tessellation)
    return;
  _impl->warp.setTessellation(tessellation);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

PhRef<PhStructuredLightResource>
PhWarpLayerComponent::getStructuredLight() const {
  return _impl->scanner;
}

void PhWarpLayerComponent::setStructuredLight(
    PhRef<PhStructuredLightResource> scanner) {
  if (_impl->scanner.shared() == scanner.shared())
    return;
  _impl->scanner = std::move(scanner);
  notifyPropertyChanged("structuredLight");
}

PhVector4f PhWarpLayerComponent::getScanRegion() const {
  return _impl->scanRegion;
}

void PhWarpLayerComponent::setScanRegion(const PhVector4f &region) {
  _impl->scanRegion = region;
  notifyPropertyChanged("scanRegion");
}

PhWarpScanFit PhWarpLayerComponent::getScanFit() const {
  return _impl->scanFit;
}

void PhWarpLayerComponent::setScanFit(PhWarpScanFit fit) {
  if (_impl->scanFit == fit)
    return;
  _impl->scanFit = fit;
  notifyPropertyChanged("scanFit");
}

const PhShape2d *PhWarpLayerComponent::shape() const { return &_impl->shape; }

void PhWarpLayerComponent::onUpdateContent() {
  if (_impl->meshDirty)
    _impl->rebuild();
}

void PhWarpLayerComponent::onLoad() { _impl->warp.ensureConsistent(); }
void PhWarpLayerComponent::onStart() { _impl->meshDirty = true; }

PH_REGISTRATION {
  PhEnum<PhWarpScanFit>("WarpScanFit")
      .module("SceneComposite")
      .value("CameraView", PhWarpScanFit::CameraView)
      .value("ModelUv", PhWarpScanFit::ModelUv);

  PhType<PhWarpLayerComponent>("WarpLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Warp")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhShapeProvider2d::Role))
      .type_meta(PhMeta::EditComponent, "WarpEditLayerComponent")
      .type_meta(PhMeta::ComponentCommands, "FitWarpToScanCommand")
      // Flat warp settings shown in the inspector (enum dropdowns / ints). The
      // data lives in the `warp` object below, so these are not serialized.
      .property("warpMode", &PhWarpLayerComponent::getWarpMode,
                &PhWarpLayerComponent::setWarpMode)
      .meta(PhMeta::Transient, true)
      // Both belong to the spline surface: a keystone is a homography through
      // the four corners, so it reads neither the interpolation nor anything
      // the grid holds beyond those corners -- which is why switching to it
      // collapses the grid to 2x2.
      .property("interpolation", &PhWarpLayerComponent::getWarpInterpolation,
                &PhWarpLayerComponent::setWarpInterpolation)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "warpMode")
      .meta(PhMeta::EditorVisibleEquals, static_cast<int>(PhWarpMode::Warp))
      .property("grid", &PhWarpLayerComponent::getGrid,
                &PhWarpLayerComponent::setGrid)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "warpMode")
      .meta(PhMeta::EditorVisibleEquals, static_cast<int>(PhWarpMode::Warp))
      // Stays: buildMesh() subdivides in both modes, and a keystone needs it
      // most -- a homography is projective, so too few vertices interpolate the
      // perspective wrongly.
      .property("tessellation", &PhWarpLayerComponent::getTessellation,
                &PhWarpLayerComponent::setTessellation)
      .meta(PhMeta::Transient, true)
      // The stored value. Edited through the flat rows above and the viewport
      // handles; a value object has no editor of its own, so showing it would
      // be an empty row.
      .property("warp", &PhWarpLayerComponent::getWarp,
                &PhWarpLayerComponent::setWarp)
      .meta(PhMeta::EditorVisible, false)
      .property("structuredLight", &PhWarpLayerComponent::getStructuredLight,
                &PhWarpLayerComponent::setStructuredLight)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A scan of the projector this layer goes out through, which Fit "
            "Warp To Scan fits it to: seen from where the camera was, the "
            "picture is then flat and square whatever it falls on.")
      .property("scanFit", &PhWarpLayerComponent::getScanFit,
                &PhWarpLayerComponent::setScanFit)
      .meta(PhMeta::Description,
            "CameraView: right from where the camera was. ModelUv: the picture "
            "lies on the model by its texture coordinates, right from "
            "anywhere; bake the scan on the projector's card first.")
      .property("scanRegion", &PhWarpLayerComponent::getScanRegion,
                &PhWarpLayerComponent::setScanRegion)
      .meta(PhMeta::Description,
            "Which part of the camera's picture this picture should fill: x, "
            "y, width, height in its pixels. Empty is all that the scan "
            "found.");
}
