#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhStereoPanorama.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

// White, and the same orange every other selected gizmo uses.
const PhColor CAMERA_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor CAMERA_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float GIZMO_WIDTH_PX = 2.0f;
// It sees in every direction, so the gizmo is a sphere of latitude rings rather
// than a frustum: there is no cone to draw.
constexpr float GIZMO_RADIUS_PX = 18.0f;
constexpr int GIZMO_SEGMENTS = 32;
constexpr float GIZMO_FALLBACK_WORLD = 0.3f;

} // namespace

struct PhPanoramicCameraComponent3d::Impl {
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  int faceSize = 1024;
  float nearPlane = 0.1f;
  float farPlane = 1000.0f;
  uint32_t cullingMask = 0xffffffffu;
  PhColor backgroundColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  PhStereoLayout stereoLayout = PhStereoLayout::None;
  bool squeezed = false;
  float eyeDistance = 0.064f;
  float convergenceDistance = 0.0f;
  int stereoViews = 8;
  PhRef<PhRenderTextureResource> target;
};

PhPanoramicCameraComponent3d::PhPanoramicCameraComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhPanoramicCameraComponent3d::~PhPanoramicCameraComponent3d() = default;

void PhPanoramicCameraComponent3d::setLayout(PhEnvironmentLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  notifyPropertyChanged("layout");
}

PhEnvironmentLayout PhPanoramicCameraComponent3d::layout() const {
  return _impl->layout;
}

void PhPanoramicCameraComponent3d::setFaceSize(int size) {
  const int clamped = std::clamp(size, 16, 4096);
  if (_impl->faceSize == clamped)
    return;
  _impl->faceSize = clamped;
  notifyPropertyChanged("faceSize");
}

int PhPanoramicCameraComponent3d::faceSize() const { return _impl->faceSize; }

void PhPanoramicCameraComponent3d::setNearPlane(float nearPlane) {
  const float clamped = std::max(nearPlane, 1e-4f);
  if (_impl->nearPlane == clamped)
    return;
  _impl->nearPlane = clamped;
  notifyPropertyChanged("nearPlane");
}

float PhPanoramicCameraComponent3d::nearPlane() const {
  return _impl->nearPlane;
}

void PhPanoramicCameraComponent3d::setFarPlane(float farPlane) {
  if (_impl->farPlane == farPlane)
    return;
  _impl->farPlane = farPlane;
  notifyPropertyChanged("farPlane");
}

float PhPanoramicCameraComponent3d::farPlane() const { return _impl->farPlane; }

void PhPanoramicCameraComponent3d::setBackgroundColor(const PhColor &color) {
  if (_impl->backgroundColor == color)
    return;
  _impl->backgroundColor = color;
  notifyPropertyChanged("backgroundColor");
}

PhColor PhPanoramicCameraComponent3d::backgroundColor() const {
  return _impl->backgroundColor;
}

PhStereoLayout PhPanoramicCameraComponent3d::stereoLayout() const {
  return _impl->stereoLayout;
}

void PhPanoramicCameraComponent3d::setStereoLayout(PhStereoLayout layout) {
  if (_impl->stereoLayout == layout)
    return;
  _impl->stereoLayout = layout;
  notifyPropertyChanged("stereoLayout");
}

bool PhPanoramicCameraComponent3d::isSqueezed() const {
  return _impl->squeezed;
}

void PhPanoramicCameraComponent3d::setSqueezed(bool squeezed) {
  if (_impl->squeezed == squeezed)
    return;
  _impl->squeezed = squeezed;
  notifyPropertyChanged("squeezed");
}

float PhPanoramicCameraComponent3d::eyeDistance() const {
  return _impl->eyeDistance;
}

void PhPanoramicCameraComponent3d::setEyeDistance(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->eyeDistance == metres)
    return;
  _impl->eyeDistance = metres;
  notifyPropertyChanged("eyeDistance");
}

float PhPanoramicCameraComponent3d::convergenceDistance() const {
  return _impl->convergenceDistance;
}

void PhPanoramicCameraComponent3d::setConvergenceDistance(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->convergenceDistance == metres)
    return;
  _impl->convergenceDistance = metres;
  notifyPropertyChanged("convergenceDistance");
}

int PhPanoramicCameraComponent3d::stereoViews() const {
  return _impl->stereoViews;
}

void PhPanoramicCameraComponent3d::setStereoViews(int views) {
  views = (std::clamp(views, PhStereoPanorama::FewestViews,
                      PhStereoPanorama::MostViews) +
           3) /
          4 * 4;
  if (_impl->stereoViews == views)
    return;
  _impl->stereoViews = views;
  notifyPropertyChanged("stereoViews");
}

float PhPanoramicCameraComponent3d::aspectRatio() const {
  const float one = phEnvLayoutAspect(_impl->layout);
  if (_impl->squeezed || !phHalvesPicture(_impl->stereoLayout))
    return one;
  return _impl->stereoLayout == PhStereoLayout::SideBySide ? 2.0f * one
                                                           : 0.5f * one;
}

void PhPanoramicCameraComponent3d::setTargetTexture(
    PhRef<PhRenderTextureResource> texture) {
  if (_impl->target.shared() == texture.shared())
    return;
  _impl->target = texture.shared();
  notifyPropertyChanged("targetTexture");
}

PhRef<PhRenderTextureResource>
PhPanoramicCameraComponent3d::targetTexture() const {
  return _impl->target.shared();
}

void PhPanoramicCameraComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!node())
    return;

  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));
  const PhColor &color =
      context.selected ? CAMERA_SELECTED_COLOR : CAMERA_COLOR;

  // Screen-sized, like the light marker: it marks a place, and a place has no
  // size of its own.
  const float perPixel = context.worldPerPixel(origin);
  const float radius =
      (perPixel > 0.0f ? perPixel * GIZMO_RADIUS_PX : GIZMO_FALLBACK_WORLD);

  // Three rings rather than one: a single camera-facing circle would read as a
  // light. What this sees is a sphere, and three great circles say sphere.
  context.batch.addCircle(origin, context.cameraRight, context.cameraUp, radius,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
  context.batch.addCircle(origin, PhVector3f(1.0f, 0.0f, 0.0f),
                          PhVector3f(0.0f, 0.0f, 1.0f), radius * 0.75f,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
  context.batch.addCircle(origin, PhVector3f(1.0f, 0.0f, 0.0f),
                          PhVector3f(0.0f, 1.0f, 0.0f), radius * 0.75f,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
}

float PhPanoramicCameraComponent3d::pick(const PhPickContext &context) const {
  if (!node())
    return -1.0f;
  const PhMatrix4f world = node()->worldMatrix();
  return context.hitMarker(PhVector3f(world(0, 3), world(1, 3), world(2, 3)),
                           GIZMO_RADIUS_PX);
}

// A marquee takes it by where it stands: the node's origin, where its gizmo is
// centred.
bool PhPanoramicCameraComponent3d::pickRect(
    const PhRectPickContext &context) const {
  if (!node())
    return false;
  const PhMatrix4f world = node()->worldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

uint32_t PhPanoramicCameraComponent3d::cullingMask() const {
  return _impl->cullingMask;
}

void PhPanoramicCameraComponent3d::setCullingMask(uint32_t layers) {
  if (_impl->cullingMask == layers)
    return;
  _impl->cullingMask = layers;
  notifyPropertyChanged("cullingMask");
}

PH_REGISTRATION {
  PhType<PhPanoramicCameraComponent3d>("PanoramicCameraComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Panoramic Camera")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .property("layout", &PhPanoramicCameraComponent3d::layout,
                &PhPanoramicCameraComponent3d::setLayout)
      .property("faceSize", &PhPanoramicCameraComponent3d::faceSize,
                &PhPanoramicCameraComponent3d::setFaceSize)
      .property("cullingMask", &PhPanoramicCameraComponent3d::cullingMask,
                &PhPanoramicCameraComponent3d::setCullingMask)
      .meta(PhMeta::Description,
            "Which nodes it shows, by their Layer, a bit each, and the sky and "
            "the fog too.")
      .property("nearPlane", &PhPanoramicCameraComponent3d::nearPlane,
                &PhPanoramicCameraComponent3d::setNearPlane)
      .property("farPlane", &PhPanoramicCameraComponent3d::farPlane,
                &PhPanoramicCameraComponent3d::setFarPlane)
      .property("backgroundColor",
                &PhPanoramicCameraComponent3d::backgroundColor,
                &PhPanoramicCameraComponent3d::setBackgroundColor)
      .property("stereoLayout", &PhPanoramicCameraComponent3d::stereoLayout,
                &PhPanoramicCameraComponent3d::setStereoLayout)
      .meta(PhMeta::Description,
            "Sees with two eyes, whichever way the head is turned, and how "
            "their pictures are laid into one: the left one on the left or at "
            "the top. Headsets take OverUnder. Straight up and down the two "
            "are one.")
      .property("squeezed", &PhPanoramicCameraComponent3d::isSqueezed,
                &PhPanoramicCameraComponent3d::setSqueezed)
      .meta(PhMeta::EditorVisibleWhen, "halvesPicture")
      .meta(PhMeta::Description,
            "Each eye's picture is pressed into its half, for players that "
            "stretch it again. Off: the target is as large as the two "
            "together, square for two of 2:1 over each other.")
      .property("eyeDistance", &PhPanoramicCameraComponent3d::eyeDistance,
                &PhPanoramicCameraComponent3d::setEyeDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::EditorVisibleWhen, "isStereo")
      .meta(PhMeta::Description, "Between the two eyes. People's are about "
                                 "0.064 apart.")
      .property("convergenceDistance",
                &PhPanoramicCameraComponent3d::convergenceDistance,
                &PhPanoramicCameraComponent3d::setConvergenceDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::EditorVisibleWhen, "isStereo")
      .meta(PhMeta::Description,
            "What is so far away is in the same place for both eyes: for a "
            "dome, how far its screen is from the middle. 0: what is "
            "endlessly far, as headsets take it.")
      .property("stereoViews", &PhPanoramicCameraComponent3d::stereoViews,
                &PhPanoramicCameraComponent3d::setStereoViews)
      .meta(PhMeta::Min, PhStereoPanorama::FewestViews)
      .meta(PhMeta::Max, PhStereoPanorama::MostViews)
      .meta(PhMeta::Step, 4)
      .meta(PhMeta::EditorVisibleWhen, "isStereo")
      .meta(PhMeta::Description,
            "From how many places round the horizon each eye is drawn. More "
            "are truer to smoke, glass and what is close by, and take longer.")
      .readOnlyProperty("isStereo",
                        [](const PhPanoramicCameraComponent3d &c) {
                          return c.stereoLayout() != PhStereoLayout::None;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("halvesPicture",
                        [](const PhPanoramicCameraComponent3d &c) {
                          return phHalvesPicture(c.stereoLayout());
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("targetTexture", &PhPanoramicCameraComponent3d::targetTexture,
                &PhPanoramicCameraComponent3d::setTargetTexture);
}
