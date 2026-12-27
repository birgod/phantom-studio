#include "scene/3d/components/PhGaussianSplatRendererComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhGaussianSplatResource.hpp"
#include "scene/3d/PhGaussianSplatDraw3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

struct PhGaussianSplatRendererComponent3d::Impl {
  PhRef<PhGaussianSplatResource> splats;
  PhGaussianSplatDraw3d::Style style;
  PhGaussianSplatDraw3d draw;
};

PhGaussianSplatRendererComponent3d::PhGaussianSplatRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhGaussianSplatRendererComponent3d::~PhGaussianSplatRendererComponent3d() =
    default;

PhRef<PhGaussianSplatResource>
PhGaussianSplatRendererComponent3d::splats() const {
  return _impl->splats;
}

void PhGaussianSplatRendererComponent3d::setSplats(
    PhRef<PhGaussianSplatResource> splats) {
  if (_impl->splats.shared() == splats.shared())
    return;
  _impl->splats = std::move(splats);
  notifyPropertyChanged("splats");
}

float PhGaussianSplatRendererComponent3d::splatScale() const {
  return _impl->style.scale;
}

void PhGaussianSplatRendererComponent3d::setSplatScale(float scale) {
  scale = std::clamp(scale, 0.01f, 10.0f);
  if (_impl->style.scale == scale)
    return;
  _impl->style.scale = scale;
  notifyPropertyChanged("splatScale");
}

int PhGaussianSplatRendererComponent3d::shDegree() const {
  return _impl->style.shDegree;
}

void PhGaussianSplatRendererComponent3d::setShDegree(int degree) {
  degree = std::clamp(degree, 0, 3);
  if (_impl->style.shDegree == degree)
    return;
  _impl->style.shDegree = degree;
  notifyPropertyChanged("shDegree");
}

bool PhGaussianSplatRendererComponent3d::drawsInPass(
    PhRender3dPass pass) const {
  return pass == PhRender3dPass::Transparent;
}

bool PhGaussianSplatRendererComponent3d::hasLiveContent() const {
  return _impl->draw.waiting();
}

void PhGaussianSplatRendererComponent3d::lateUpdateContent() {
  if (auto *resource = _impl->splats.get())
    _impl->draw.prepare(*resource);
}

void PhGaussianSplatRendererComponent3d::render3d(
    const PhRender3dContext &context) {
  if (auto *resource = _impl->splats.get())
    _impl->draw.draw(context, *resource,
                     node() ? node()->worldMatrix() : PhMatrix4f::Identity(),
                     _impl->style);
}

void PhGaussianSplatRendererComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (!context.forMarks)
    return;
  if (auto *resource = _impl->splats.get())
    _impl->draw.drawMarks(
        context, *resource,
        node() ? node()->worldMatrix() : PhMatrix4f::Identity(), _impl->style);
}

float PhGaussianSplatRendererComponent3d::pick(
    const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return -1.0f;
  auto *resource = _impl->splats.get();
  if (!resource)
    return -1.0f;
  // The box round the splats' centres: picking one of a million is not what
  // a click on a scan means.
  const PhAABB bounds = resource->localBounds();
  if (!bounds.isValid())
    return -1.0f;
  const PhMatrix4f toLocal = node()->worldMatrix().inverse();
  const auto o =
      toLocal * PhVector4f(context.rayOrigin.x(), context.rayOrigin.y(),
                           context.rayOrigin.z(), 1.0f);
  const auto d =
      toLocal * PhVector4f(context.rayDirection.x(), context.rayDirection.y(),
                           context.rayDirection.z(), 0.0f);
  float t = 0.0f;
  return bounds.intersectRay(PhVector3f(o(0), o(1), o(2)),
                             PhVector3f(d(0), d(1), d(2)), t)
             ? t
             : -1.0f;
}

void PhGaussianSplatRendererComponent3d::onStop() { _impl->draw.release(); }

PH_REGISTRATION {
  PhType<PhGaussianSplatRendererComponent3d>("GaussianSplatRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Gaussian Splats")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Description,
                "Shows a Gaussian splatted scene (a 3DGS .ply or a .splat) "
                "where its node is.")
      .property("splats", &PhGaussianSplatRendererComponent3d::splats,
                &PhGaussianSplatRendererComponent3d::setSplats)
      .meta(PhMeta::Description, "The splats to show.")
      .property("splatScale", &PhGaussianSplatRendererComponent3d::splatScale,
                &PhGaussianSplatRendererComponent3d::setSplatScale)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much bigger than they are the splats are drawn: below 1 "
            "shows the scene coming apart into them.")
      .property("shDegree", &PhGaussianSplatRendererComponent3d::shDegree,
                &PhGaussianSplatRendererComponent3d::setShDegree)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 3)
      .meta(PhMeta::Description,
            "The highest degree of the splats' colour changing with the "
            "direction seen from: 0 is one colour from anywhere, the "
            "cheapest; 3 all a 3DGS file has.");
}
