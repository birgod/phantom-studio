#include "scene/3d/components/PhSolidComponent3d.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhSolidFieldBaker.hpp"
#include "render/PhSolidSurface3d.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace {

const PhColor kGizmoColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kSmallest = 0.001f; // metres

const PhAABB &cube() {
  static const PhAABB box = [] {
    PhAABB unit;
    unit.expand(PhVector3f(-0.5f, -0.5f, -0.5f));
    unit.expand(PhVector3f(0.5f, 0.5f, 0.5f));
    return unit;
  }();
  return box;
}

// By their bits: x, y, z.
std::array<PhVector3f, 8> cornersOf(const PhMatrix4f &box) {
  std::array<PhVector3f, 8> corners;
  for (int i = 0; i < 8; ++i) {
    const auto at =
        box * PhVector4f((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f,
                         (i & 4) ? 0.5f : -0.5f, 1.0f);
    corners[i] = PhVector3f(at(0), at(1), at(2));
  }
  return corners;
}

} // namespace

struct PhSolidComponent3d::Impl {
  std::shared_ptr<PhSolidSurface3d> surface =
      std::make_shared<PhSolidSurface3d>();
  std::shared_ptr<PhMesh3dResource> mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f));
  bool castShadows = true;
  uint32_t collisionLayer = 0;
  PhMotionTrack motion;
  PhSolidFieldBaker baker;
  PhVector3f scale{1.0f, 1.0f, 1.0f}; // the last one it was measured with

  // The shader hasLiveContent last found, and the one a step was drawn for
  // (PhLayerShaderComponent::Impl).
  mutable std::shared_ptr<const PhShaderGraphProgram> found;
  std::shared_ptr<const PhShaderGraphProgram> shown;
  mutable PhShaderGraphInputs::Tables foundTables;
  PhShaderGraphInputs::Tables shownTables;

  // Where the node is now; false where there is nothing to draw.
  bool settle(const PhNode3d *node) {
    if (!node || !surface->isReady())
      return false;
    surface->place.world = node->worldMatrix();
    return !surface->place.isFlat();
  }
  PhMatrix4f boxOf(const PhNode3d &node) const {
    PhSolidSurface3d::Place place = surface->place;
    place.world = node.worldMatrix();
    return place.box();
  }
  // With `bind` between the cube's buffers and its draw.
  template <typename Bind>
  void draw(PhGpuCommandBuffer &commands, Bind &&bind) const {
    const PhMesh3dResource::View view = mesh->view();
    auto *vertices = view.vertexBuffer();
    auto *indices = view.indexBuffer();
    if (!vertices || !indices)
      return;
    commands.bindVertexBuffer(0, *vertices, 0);
    commands.bindIndexBuffer(*indices, 0, false);
    if (bind(view.vertexLayout()))
      commands.drawIndexed(view.mesh().indexCount(), 1, 0, 0, 0);
  }
};

PhSolidComponent3d::PhSolidComponent3d() : _impl(std::make_unique<Impl>()) {}
PhSolidComponent3d::~PhSolidComponent3d() = default;

PhRef<PhGeometryGraphResource> PhSolidComponent3d::graph() const {
  return std::dynamic_pointer_cast<PhGeometryGraphResource>(
      _impl->surface->inputs.graph());
}

void PhSolidComponent3d::setGraph(PhRef<PhGeometryGraphResource> graph) {
  if (!_impl->surface->inputs.setGraph(graph.shared()))
    return;
  notifyPropertyChanged("graph");
  // What there is to set comes from the graph.
  notifyPropertyChanged("parameters");
  notifyPropertyChanged("textures");
  notifyPropertyChanged("luts");
}

const PhVariant &PhSolidComponent3d::values() const {
  return _impl->surface->inputs.values();
}

void PhSolidComponent3d::setValues(const PhVariant &values) {
  _impl->surface->inputs.setValues(values);
  notifyPropertyChanged("values");
}

void PhSolidComponent3d::setValue(const std::string &name,
                                  const PhVariant &value) {
  _impl->surface->inputs.setValue(name, value);
  notifyPropertyChanged("values");
}

PhSolidComponent3d::Textures PhSolidComponent3d::textures() const {
  return _impl->surface->inputs.textures();
}

void PhSolidComponent3d::setTextures(const Textures &textures) {
  _impl->surface->inputs.setTextures(textures);
  notifyPropertyChanged("textures");
}

void PhSolidComponent3d::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  _impl->surface->inputs.setTexture(name, std::move(texture));
  notifyPropertyChanged("textures");
}

PhSolidComponent3d::Luts PhSolidComponent3d::luts() const {
  return _impl->surface->inputs.luts();
}

void PhSolidComponent3d::setLuts(const Luts &luts) {
  _impl->surface->inputs.setLuts(luts);
  notifyPropertyChanged("luts");
}

void PhSolidComponent3d::setLut(const std::string &name,
                                std::shared_ptr<PhColorLutResource> lut) {
  _impl->surface->inputs.setLut(name, std::move(lut));
  notifyPropertyChanged("luts");
}

bool PhSolidComponent3d::hasLuts() const {
  return _impl->surface->inputs.hasLuts();
}

PhVariant PhSolidComponent3d::parameters() const {
  return _impl->surface->inputs.parameters();
}

const PhVector3f &PhSolidComponent3d::size() const {
  return _impl->surface->place.size;
}

void PhSolidComponent3d::setSize(const PhVector3f &size) {
  change(_impl->surface->place.size,
         PhVector3f(std::max(size.x(), kSmallest),
                    std::max(size.y(), kSmallest),
                    std::max(size.z(), kSmallest)),
         "size");
}

int PhSolidComponent3d::steps() const { return _impl->surface->place.steps; }

void PhSolidComponent3d::setSteps(int steps) {
  change(_impl->surface->place.steps, std::clamp(steps, 8, 1024), "steps");
}

float PhSolidComponent3d::tolerance() const {
  return _impl->surface->place.tolerance;
}

void PhSolidComponent3d::setTolerance(float metres) {
  change(_impl->surface->place.tolerance, std::clamp(metres, 1e-5f, 1.0f),
         "tolerance");
}

float PhSolidComponent3d::stride() const {
  return _impl->surface->place.stride;
}

void PhSolidComponent3d::setStride(float share) {
  change(_impl->surface->place.stride, std::clamp(share, 0.05f, 1.0f),
         "stride");
}

bool PhSolidComponent3d::castShadows() const { return _impl->castShadows; }

void PhSolidComponent3d::setCastShadows(bool castShadows) {
  change(_impl->castShadows, castShadows, "castShadows");
}

uint32_t PhSolidComponent3d::collisionLayer() const {
  return _impl->collisionLayer;
}

void PhSolidComponent3d::setCollisionLayer(uint32_t layer) {
  change(_impl->collisionLayer, layer, "collisionLayer");
}

PhSolidComponent3d::Measured PhSolidComponent3d::measured() const {
  Measured measured;
  if (!_impl->settle(node()))
    return measured;
  Eigen::Matrix4f frame = node()->worldMatrix().toEigen();
  Eigen::Vector3f scale =
      frame.topLeftCorner<3, 3>().colwise().norm().transpose();
  // Not another for each rounding as the node turns.
  if (scale.isApprox(_impl->scale.toEigen(), 1e-4f))
    scale = _impl->scale.toEigen();
  _impl->scale = PhVector3f(scale);
  for (int axis = 0; axis < 3; ++axis)
    frame.col(axis) /= scale[axis];
  measured.frame = PhMatrix4f(frame);
  measured.half =
      PhVector3f(Eigen::Vector3f(0.5f * size().toEigen().cwiseProduct(scale)));
  measured.field =
      _impl->baker.of(*_impl->surface, _impl->scale, contentTime());
  return measured;
}

bool PhSolidComponent3d::isMeasuring() const { return _impl->baker.isBusy(); }

bool PhSolidComponent3d::hasLiveContent() const {
  const auto given = _impl->surface->inputs.given();
  _impl->found = given->program();
  _impl->foundTables = given->tables;
  return _impl->found != _impl->shown ||
         _impl->foundTables != _impl->shownTables || given->isLive() ||
         isMeasuring();
}

void PhSolidComponent3d::onUpdateContent() {
  _impl->shown = _impl->found;
  _impl->shownTables = _impl->foundTables;
  _impl->surface->inputs.given()->updateTextures();
  _impl->baker.update();
}

void PhSolidComponent3d::render3d(const PhRender3dContext &context) {
  if (!_impl->settle(node()))
    return;
  PhMaterialRenderContext drawn;
  drawn.modelMatrix = _impl->surface->place.box();
  drawn.mvp = context.viewProjection * drawn.modelMatrix;
  drawn.viewProjection = context.viewProjection;
  drawn.cameraPosition = context.cameraPosition;
  drawn.time = context.time;
  drawn.fog = context.fog;
  drawn.lighting = context.lighting;
  drawn.shadingMode = context.shadingMode;
  drawn.sampleCount = context.sampleCount;
  drawn.mirrored = drawn.modelMatrix.determinant() < 0.0f;
  _impl->draw(context.commandBuffer, [&](PhMeshVertexLayout vertices) {
    drawn.vertexLayout = vertices;
    return _impl->surface->bind(context.commandBuffer, drawn);
  });
}

void PhSolidComponent3d::renderDepth3d(const PhDepthRender3dContext &context) {
  if ((!_impl->castShadows && !context.forView) || !_impl->settle(node()))
    return;
  _impl->draw(context.commandBuffer, [&](PhMeshVertexLayout vertices) {
    return _impl->surface->bindDepth(context.commandBuffer, vertices,
                                     context.viewProjection, context.time);
  });
}

bool PhSolidComponent3d::takeMotion3d(PhGpuCommandBuffer &, double time,
                                      double previousTime) {
  return node() &&
         _impl->motion.step(time, previousTime, node()->worldMatrix());
}

void PhSolidComponent3d::renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                                        const PhMotionView &view) {
  if (!_impl->settle(node()))
    return;
  _impl->draw(commandBuffer, [&](PhMeshVertexLayout vertices) {
    return _impl->surface->bindMotion(commandBuffer, vertices, view,
                                      _impl->motion.previous(), contentTime());
  });
}

uint64_t PhSolidComponent3d::depthSignature() const {
  if (!_impl->castShadows || !_impl->settle(node()))
    return 0;
  return _impl->surface->depthSignature(contentTime());
}

PhAABB PhSolidComponent3d::worldBounds() const {
  if (!_impl->castShadows || !_impl->surface->isReady())
    return {};
  return worldBox();
}

PhAABB PhSolidComponent3d::worldBox() const {
  return node() ? cube().transformed(_impl->boxOf(*node())) : PhAABB{};
}

void PhSolidComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!context.selected || !node())
    return;
  const auto corners = cornersOf(_impl->boxOf(*node()));
  for (int from = 0; from < 8; ++from)
    for (int axis = 1; axis < 8; axis <<= 1)
      if (!(from & axis))
        context.batch.addLine(corners[from], corners[from | axis], 1.0f,
                              kGizmoColor);
}

// Its box: the shape in it is known to the GPU alone.
float PhSolidComponent3d::pick(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return -1.0f;
  const PhMatrix4f box = _impl->boxOf(*node());
  if (box.determinant() == 0.0f)
    return -1.0f;
  const PhMatrix4f toCube = box.inverse();
  const PhVector3f &from = context.rayOrigin;
  const PhVector3f &along = context.rayDirection;
  const auto o = toCube * PhVector4f(from.x(), from.y(), from.z(), 1.0f);
  const auto d = toCube * PhVector4f(along.x(), along.y(), along.z(), 0.0f);
  float t = 0.0f;
  // From within it, what is in it is meant, not the box round the eye.
  return cube().intersectRay(PhVector3f(o(0), o(1), o(2)),
                             PhVector3f(d(0), d(1), d(2)), t)
             ? t
             : -1.0f;
}

bool PhSolidComponent3d::pickRect(const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return false;
  const auto corners = cornersOf(_impl->boxOf(*node()));
  static constexpr int kSides[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6},
                                       {0, 1, 5, 4}, {2, 3, 7, 6},
                                       {0, 2, 6, 4}, {1, 3, 7, 5}};
  return std::ranges::any_of(kSides, [&](const int (&side)[4]) {
    const PhVector3f polygon[4] = {corners[side[0]], corners[side[1]],
                                   corners[side[2]], corners[side[3]]};
    return context.overlaps(std::span<const PhVector3f>(polygon));
  });
}

PH_REGISTRATION {
  PhType<PhSolidComponent3d>("SolidComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Solid")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Description,
                "Shows the solid of a geometry graph where its node is: a "
                "shape with no mesh, lit and casting shadows as one.")
      .property("graph", &PhSolidComponent3d::graph,
                &PhSolidComponent3d::setGraph)
      .meta(PhMeta::Description,
            "The geometry graph whose Solid Output it shows.")
      .property("values", &PhSolidComponent3d::values,
                &PhSolidComponent3d::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "An object by the names the graph gives its values: a number, or "
            "a list of them for a vector or a colour (linear, 0 to 1). One "
            "left out has the graph's own default.")
      .property("textures", &PhSolidComponent3d::textures,
                &PhSolidComponent3d::setTextures)
      .meta(PhMeta::PictureUse, "Any")
      .meta(PhMeta::Description,
            "The textures the graph names, by those names.")
      .property("luts", &PhSolidComponent3d::luts, &PhSolidComponent3d::setLuts)
      .meta(PhMeta::EditorVisibleWhen, "hasLuts")
      .meta(PhMeta::Description,
            "The colour lookup tables the graph names, by those names.")
      .readOnlyProperty("hasLuts", &PhSolidComponent3d::hasLuts)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("parameters", &PhSolidComponent3d::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}.")
      .property("size", &PhSolidComponent3d::size, &PhSolidComponent3d::setSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The sides of the box round the node that the shape is in; what "
            "reaches out of it is cut off. The smaller, the faster.")
      .property("steps", &PhSolidComponent3d::steps,
                &PhSolidComponent3d::setSteps)
      .meta(PhMeta::Min, 8)
      .meta(PhMeta::Max, 1024)
      .meta(PhMeta::Description,
            "How often a pixel asks the graph at most on its way to the shape. "
            "Raise it where edges seen at a slant have holes.")
      .property("tolerance", &PhSolidComponent3d::tolerance,
                &PhSolidComponent3d::setTolerance)
      .meta(PhMeta::Min, 0.00001)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.0005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How near to the shape counts as there. Larger is faster and "
            "loses detail.")
      .property("stride", &PhSolidComponent3d::stride,
                &PhSolidComponent3d::setStride)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much of the distance the graph gives is gone at once. Lower "
            "it where a noise or a twist tears the shape; it takes more steps.")
      .property("castShadows", &PhSolidComponent3d::castShadows,
                &PhSolidComponent3d::setCastShadows)
      .property("collisionLayer", &PhSolidComponent3d::collisionLayer,
                &PhSolidComponent3d::setCollisionLayer)
      .meta(PhMeta::Description,
            "Which particles and smoke run into its shape, a bit each: those "
            "with one of these in their Collision Mask. 0 for none. What is "
            "thinner than about a sixtieth of its box they go through.")
      .method("setValue", &PhSolidComponent3d::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the graph's own default again.")
      .method("setTexture", &PhSolidComponent3d::setTexture)
      .params({"name", "texture"})
      .method("setLut", &PhSolidComponent3d::setLut)
      .params({"name", "lut"});
}
