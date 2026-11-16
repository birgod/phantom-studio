#include "scene/composite/components/PhWarpLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhShape2d.hpp"
#include "scene/PhComponentRules.hpp"

struct PhWarpLayerComponent::Impl {
  PhWarp2d warp;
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

const PhShape2d *PhWarpLayerComponent::shape() const { return &_impl->shape; }

void PhWarpLayerComponent::onUpdateContent() {
  if (_impl->meshDirty)
    _impl->rebuild();
}

void PhWarpLayerComponent::onLoad() { _impl->warp.ensureConsistent(); }
void PhWarpLayerComponent::onStart() { _impl->meshDirty = true; }

PH_REGISTRATION {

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
      .meta(PhMeta::EditorVisible, false);
}
