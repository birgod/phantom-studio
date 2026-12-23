#include "scene/composite/components/PhParticleLayerComponent.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhParticleForceLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

// A layer's frame with a depth as wide as the layer is: a particle's size
// follows from all three axes.
Eigen::Matrix4f frameOf(const PhLayer *layer) {
  Eigen::Matrix4f frame = Eigen::Matrix4f::Identity();
  if (!layer)
    return frame;
  const Eigen::Matrix4f placed = layer->worldMatrix().toEigen();
  const float area = std::abs(placed.topLeftCorner<2, 2>().determinant());
  // Scaled to nothing, it has no inverse, and what is born from one never
  // comes back.
  if (area > 1e-12f) {
    frame = placed;
    frame(2, 2) = std::sqrt(area);
  }
  return frame;
}

Eigen::Matrix4f scaling(float factor) {
  return Eigen::Vector4f(factor, factor, factor, 1.0f).asDiagonal();
}

} // namespace

PhParticleLayerComponent::PhParticleLayerComponent() { setName("Particles"); }
PhParticleLayerComponent::~PhParticleLayerComponent() = default;

float PhParticleLayerComponent::pixelsPerUnit() const { return _pixelsPerUnit; }
void PhParticleLayerComponent::setPixelsPerUnit(float pixels) {
  pixels = std::max(pixels, 1e-3f);
  if (_pixelsPerUnit == pixels)
    return;
  _pixelsPerUnit = pixels;
  notifyPropertyChanged("pixelsPerUnit");
}

bool PhParticleLayerComponent::drawSource(PhGpuCommandBuffer &cb,
                                          PhLayer &source) {
  std::vector<PhLayer *> drawn;
  phCollectDrawLayerSubtree(&source, drawn);
  // One hidden, for its particles to be all there is to see of it.
  if (drawn.empty() && !source.isShown()) {
    drawn.push_back(&source);
    phCollectDrawLayers(&source, drawn);
  }
  if (!_picture.ensure(static_cast<int>(std::ceil(source.size().x())),
                       static_cast<int>(std::ceil(source.size().y())),
                       /*mipmaps=*/false, PhColor(0.0f, 0.0f, 0.0f, 0.0f),
                       phLayerTargetFormat(source.scene())))
    return false;
  // It may hold this very emitter, whose particles are not what they are born
  // on.
  _drawingSource = true;
  const bool rendered = _picture.render(cb, source, drawn);
  _drawingSource = false;
  return rendered;
}

std::vector<PhParticleSystem::Force>
PhParticleLayerComponent::forces(const Eigen::Matrix4f &toSpace) const {
  std::vector<PhParticleSystem::Force> placed;
  if (!layer() || !forceMask())
    return placed;
  const PhLayer *canvas = PhSceneComposite::enclosingCanvas(layer());
  const Eigen::Matrix4f world = frameOf(canvas);
  const Eigen::Matrix4f fromScene = world.inverse();
  for (auto *each : PhParticleForceRoll::of(layer()->scene())) {
    const auto *component = dynamic_cast<PhParticleForceLayerComponent *>(each);
    // Another canvas is a world of its own.
    if (!component || !component->reaches(forceMask()) ||
        PhSceneComposite::enclosingCanvas(component->layer()) != canvas)
      continue;
    // The layer's rect as it lies on the canvas.
    const Eigen::Matrix4f rect =
        fromScene * component->layer()->renderMatrix().toEigen();
    const Eigen::Vector2f right = rect.block<2, 1>(0, 0),
                          up = rect.block<2, 1>(0, 1);
    if (right.norm() < 1e-6f || up.norm() < 1e-6f)
      continue;
    PhParticleSystem::Force force;
    force.id = std::hash<std::string>{}(component->id());
    force.force = component->force();
    force.flat = true;
    force.halfSize =
        PhVector3f(right.norm(), up.norm(), 1.0f) * (0.5f / _pixelsPerUnit);
    // Round what looks at the canvas.
    if (force.force.kind == PhParticleForceKind::Vortex)
      force.axis = PhVector3f(0.0f, 0.0f, 1.0f);
    Eigen::Matrix4f frame = Eigen::Matrix4f::Identity();
    frame.block<2, 1>(0, 1) = up.normalized();
    // Across that, whichever way round the layer is flipped.
    frame.block<2, 1>(0, 0) = Eigen::Vector2f(up.y(), -up.x()).normalized();
    frame.block<2, 1>(0, 3) =
        (rect * Eigen::Vector4f(0.5f, 0.5f, 0.0f, 1.0f)).head<2>();
    force.matrix.toEigen() =
        Eigen::Matrix4f(toSpace * world * frame * scaling(_pixelsPerUnit));
    placed.push_back(force);
  }
  return placed;
}

// Here rather than with the content: whatever moves the layer has done so by
// now, and one nobody draws costs nothing.
void PhParticleLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  if (_drawingSource)
    return;
  using Kind = PhParticleSystem::Source::Kind;
  PhParticleSystem::Source from;
  Eigen::Matrix4f fromScene = Eigen::Matrix4f::Identity();
  if (auto *shown = source().get()) {
    from.kind = Kind::Texture;
    fromScene = shown->renderMatrix().toEigen();
    if (drawSource(cb, *shown)) {
      from.texture = _picture.texture();
      from.sampler = _picture.sampler();
      from.premultiplied = true;
    }
  } else if (sourceTexture() && layer()) {
    from = textureSource();
    fromScene = layer()->renderMatrix().toEigen();
  }
  PhMatrix4f emitter;
  PhMatrix4f fromSpace;
  // The world of a layer is its canvas: moving that takes them along.
  const bool local = space() == PhParticleSpace::Local;
  const Eigen::Matrix4f toSpace =
      scaling(1.0f / _pixelsPerUnit) *
      frameOf(local ? layer() : PhSceneComposite::enclosingCanvas(layer()))
          .inverse();
  emitter.toEigen() = local ? Eigen::Matrix4f(Eigen::Matrix4f::Identity())
                            : Eigen::Matrix4f(toSpace * frameOf(layer()) *
                                              scaling(_pixelsPerUnit));
  fromSpace.toEigen() = toSpace * fromScene;
  setForces(forces(toSpace));
  // Into the same commands: the picture is in them too.
  prepareParticles(emitter, from, fromSpace, &cb);
}

void PhParticleLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho,
                                        PhGpuTextureFormat colorFormat) {
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gpu || !layer() || _drawingSource)
    return;
  const Eigen::Matrix4f canvas =
      frameOf(PhSceneComposite::enclosingCanvas(layer()));
  PhParticleSystem::View view;
  view.colorFormat = colorFormat;
  view.hasDepth = false;
  view.sampleCount = gpu->msaaSampleCount();
  view.model.toEigen() =
      (space() == PhParticleSpace::Local ? frameOf(layer()) : canvas) *
      scaling(_pixelsPerUnit);
  // Some depth, for a direction to look in, and too little for anything to
  // leave the clip volume.
  view.viewProjection = ortho;
  view.viewProjection.toEigen().row(2) << 0.0f, 0.0f, 1e-6f, 0.5f;
  // Whatever it is drawn into has a pixel for each of the canvas's.
  view.viewportHeight = 2.0f / (ortho.toEigen().row(1).head<3>().norm() *
                                canvas.col(1).head<3>().norm());
  view.tint.a = layer()->opacity();
  drawParticles(cb, view);
}

void PhParticleLayerComponent::onRewind() {
  if (transport()->playbackState() == PhPlaybackState::Stopped)
    return;
  const bool plays = transport()->playbackState() != PhPlaybackState::Paused;
  seek(0.0);
  if (plays)
    play();
}

// What there is to take hold of; they go where they go.
PhVector2f PhParticleLayerComponent::preferredLayerSize() const {
  return {100.0f, 100.0f};
}

PH_REGISTRATION {
  PhType<PhParticleLayerComponent> type("ParticleLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite");
  phRegisterParticleHost(
      type, "A layer to send them out from in place of the asset's shape: what "
            "it draws, text and movies alike. It may be hidden.");
  type.property("pixelsPerUnit", &PhParticleLayerComponent::pixelsPerUnit,
                &PhParticleLayerComponent::setPixelsPerUnit)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How many of the canvas's pixels are one unit of the asset's "
            "sizes and speeds.");
}
