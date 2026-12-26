#include "scene/3d/components/PhUvCameraComponent3d.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhUvPicture.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <utility>

namespace {

const PhColor kColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kLinePixels = 2.0f;
constexpr float kGizmoPixels = 16.0f;
constexpr float kFallbackSize = 0.2f;
constexpr int kLargest = 16384;

} // namespace

void PhUvCameraComponent3d::setSubject(PhRef<PhNode3d> subject) {
  _subject = std::move(subject);
  notifyPropertyChanged("subject");
}

void PhUvCameraComponent3d::setResolution(const PhVector2i &resolution) {
  const PhVector2i size(std::clamp(resolution.x(), 1, kLargest),
                        std::clamp(resolution.y(), 1, kLargest));
  if (_resolution == size)
    return;
  _resolution = size;
  notifyPropertyChanged("resolution");
}

float PhUvCameraComponent3d::aspectRatio() const {
  return static_cast<float>(_resolution.x()) /
         static_cast<float>(_resolution.y());
}

void PhUvCameraComponent3d::setBorder(int pixels) {
  pixels = std::clamp(pixels, 0, PhUvPicture::MostBorder);
  if (_border == pixels)
    return;
  _border = pixels;
  notifyPropertyChanged("border");
}

void PhUvCameraComponent3d::setFlipsX(bool flips) {
  if (_flipsX == flips)
    return;
  _flipsX = flips;
  notifyPropertyChanged("flipsX");
}

void PhUvCameraComponent3d::setFlipsY(bool flips) {
  if (_flipsY == flips)
    return;
  _flipsY = flips;
  notifyPropertyChanged("flipsY");
}

void PhUvCameraComponent3d::setTargetTexture(
    PhRef<PhRenderTextureResource> texture) {
  _target = std::move(texture);
  notifyPropertyChanged("targetTexture");
}

PhVector3f PhUvCameraComponent3d::place() const {
  const PhMatrix4f world = node()->worldMatrix();
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// A sheet with a cross on it: it has no way it looks.
void PhUvCameraComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhVector3f middle = place();
  const float pixel = context.worldPerPixel(middle);
  const float half = pixel > 0.0f ? pixel * kGizmoPixels : kFallbackSize;
  const PhVector3f right = context.cameraRight * half;
  const PhVector3f up = context.cameraUp * half;
  const PhVector3f corners[] = {middle - right - up, middle + right - up,
                                middle + right + up, middle - right + up};
  const PhColor &color = context.selected ? kSelectedColor : kColor;
  for (int i = 0; i < 4; ++i)
    context.batch.addLine(corners[i], corners[(i + 1) % 4], kLinePixels, color);
  context.batch.addLine(middle - right, middle + right, kLinePixels, color);
  context.batch.addLine(middle - up, middle + up, kLinePixels, color);
}

float PhUvCameraComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(place(), kGizmoPixels) : -1.0f;
}

bool PhUvCameraComponent3d::pickRect(const PhRectPickContext &context) const {
  return node() && context.containsPoint(place());
}

PH_REGISTRATION {
  PhType<PhUvCameraComponent3d>("UvCameraComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "UV Camera")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .property("subject", &PhUvCameraComponent3d::subject,
                &PhUvCameraComponent3d::setSubject)
      .meta(PhMeta::Description,
            "The node whose meshes, and those under it, are laid out flat by "
            "their first texture coordinates, with their materials and the "
            "scene's light on them. Highlights and reflections are seen from "
            "where this camera stands.")
      .property("resolution", &PhUvCameraComponent3d::resolution,
                &PhUvCameraComponent3d::setResolution)
      .meta(PhMeta::Min, 1)
      .property("border", &PhUvCameraComponent3d::border,
                &PhUvCameraComponent3d::setBorder)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, PhUvPicture::MostBorder)
      .meta(PhMeta::Description,
            "How far the colours go on round each part, so that no seam shows "
            "where the picture is a texture.")
      .property("flipsX", &PhUvCameraComponent3d::flipsX,
                &PhUvCameraComponent3d::setFlipsX)
      .meta(PhMeta::Description, "Left to right.")
      .property("flipsY", &PhUvCameraComponent3d::flipsY,
                &PhUvCameraComponent3d::setFlipsY)
      .meta(PhMeta::Description, "Upside down, for programs that count a "
                                 "texture from its bottom.")
      .property("targetTexture", &PhUvCameraComponent3d::targetTexture,
                &PhUvCameraComponent3d::setTargetTexture)
      .meta(PhMeta::NoLease);
}
