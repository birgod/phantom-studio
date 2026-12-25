#include "scene/3d/PhMaterial3dPreview.hpp"

#include "core/PhImage.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPreviewOrbit3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dRenderer.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

namespace {

constexpr float kFovDegrees = 40.0f;
constexpr float kPi = std::numbers::pi_v<float>;
// Every shape fits about this radius, so the view is framed once and stays put
// when the shape changes.
constexpr float kShapeRadius = 0.5f;
constexpr float kPlaneSize = 0.9f;
const PhVector3f kHomeDirection(0.25f, 0.2f, 1.0f);
constexpr int kShapeCount =
    static_cast<int>(PhMaterialPreviewShape::Capsule) + 1;

std::shared_ptr<PhMesh3dResource> makeShapeMesh(PhMaterialPreviewShape shape) {
  using namespace PhPrimitiveMesh3d;
  std::shared_ptr<PhMesh3d> mesh;
  switch (shape) {
  case PhMaterialPreviewShape::Sphere:
    mesh = makeSphereGeometry(kShapeRadius, 48, 24);
    break;
  case PhMaterialPreviewShape::Box:
    mesh = makeBoxGeometry(0.7f, 0.7f, 0.7f);
    break;
  case PhMaterialPreviewShape::Plane:
    // The upright quad, not the ground plane: it faces the camera's home view,
    // and its V runs down the picture, so a texture reads the right way up.
    mesh = makeQuadGeometry(kPlaneSize, kPlaneSize);
    break;
  case PhMaterialPreviewShape::Cylinder:
    mesh = makeCylinderGeometry(0.4f, 0.8f, 48);
    break;
  case PhMaterialPreviewShape::Torus:
    mesh = makeTorusGeometry(0.36f, 0.14f, 48, 24);
    break;
  case PhMaterialPreviewShape::Capsule:
    mesh = makeCapsuleGeometry(0.25f, 0.5f, 48, 12);
    break;
  }
  return mesh ? std::make_shared<PhMesh3dResource>(std::move(mesh)) : nullptr;
}

// A torus lies in the ground plane, which from the home view is almost edge
// on; tilted towards the camera its hole shows.
PhQuaternionf shapeRotation(PhMaterialPreviewShape shape) {
  if (shape == PhMaterialPreviewShape::Torus)
    return PhQuaternionf(PhVector3f::UnitX(), kPi / 3.0f);
  return PhQuaternionf::Identity();
}

} // namespace

struct PhMaterial3dPreview::Impl {
  std::unique_ptr<PhScene3d> scene;
  std::array<std::shared_ptr<PhMesh3dResource>, kShapeCount> meshes;
  PhMaterialPreviewShape shape = PhMaterialPreviewShape::Sphere;
  bool flat = false;
  PhNode3d *shapeNode = nullptr;
  PhNode3d *cameraNode = nullptr;
  PhMeshComponent3d *meshComponent = nullptr;
  PhMeshRendererComponent3d *meshRenderer = nullptr;
  PhPreviewOrbit3d orbit;
  PhScene3dRenderer renderer;

  bool applyShape() {
    auto &mesh = meshes[static_cast<int>(shape)];
    if (!mesh)
      mesh = makeShapeMesh(shape);
    if (!mesh)
      return false;
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    shapeNode->transform().setRotation(shapeRotation(shape));
    return true;
  }

  void applyView() {
    constexpr float halfAngle = kFovDegrees * (kPi / 180.0f) * 0.5f;
    if (flat)
      orbit.frame(PhVector3f::Zero(), kPlaneSize * 0.5f / std::tan(halfAngle),
                  PhVector3f::UnitZ());
    else
      orbit.frame(PhVector3f::Zero(),
                  kShapeRadius / std::sin(halfAngle) * 1.15f, kHomeDirection);
    orbit.apply(*cameraNode);
  }

  bool ensureScene() {
    if (scene)
      return true;

    auto builtScene = std::make_unique<PhScene3d>();
    auto *node = builtScene->rootNode()->createChild("PreviewShape");
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    node->addComponent(meshComp);
    auto mr = std::make_shared<PhMeshRendererComponent3d>();
    node->addComponent(mr);

    constexpr float fovRadians = kFovDegrees * (kPi / 180.0f);
    const float distance = kShapeRadius / std::sin(fovRadians * 0.5f) * 1.15f;
    auto *builtCameraNode =
        builtScene->rootNode()->createChild("PreviewCamera");
    auto camera = std::make_shared<PhCameraComponent3d>();
    builtCameraNode->addComponent(camera);
    // Square, drawn at whatever size the thumbnail is: only the shape matters.
    camera->setResolution({1, 1});
    camera->setPerspective(kFovDegrees, distance * 0.1f,
                           distance + kShapeRadius * 4.0f);
    builtScene->setRuntimeCamera(camera.get());

    shapeNode = node;
    cameraNode = builtCameraNode;
    applyView();
    meshComponent = meshComp.get();
    meshRenderer = mr.get();
    scene = std::move(builtScene);
    return applyShape();
  }
};

PhMaterial3dPreview::PhMaterial3dPreview() : _impl(std::make_unique<Impl>()) {}

PhMaterial3dPreview::~PhMaterial3dPreview() = default;

void PhMaterial3dPreview::setShape(PhMaterialPreviewShape shape) {
  if (shape == _impl->shape)
    return;
  _impl->shape = shape;
  if (_impl->scene)
    _impl->applyShape();
}

PhMaterialPreviewShape PhMaterial3dPreview::shape() const {
  return _impl->shape;
}

void PhMaterial3dPreview::setFlat(bool flat) {
  if (flat == _impl->flat)
    return;
  _impl->flat = flat;
  if (flat)
    setShape(PhMaterialPreviewShape::Plane);
  if (_impl->scene)
    _impl->applyView();
}

void PhMaterial3dPreview::setToneMapping(PhToneMapping mode) {
  _impl->renderer.postProcess().setToneMapping(mode);
}

void PhMaterial3dPreview::rotate(float yaw, float pitch) {
  _impl->orbit.rotate(yaw, pitch);
  if (_impl->cameraNode)
    _impl->orbit.apply(*_impl->cameraNode);
}

void PhMaterial3dPreview::resetView() {
  _impl->orbit.reset();
  if (_impl->cameraNode)
    _impl->orbit.apply(*_impl->cameraNode);
}

std::shared_ptr<PhImage> PhMaterial3dPreview::render(
    const std::shared_ptr<PhMaterial3dResource> &material, int size) {
  if (!material || size <= 0 || !_impl->ensureScene())
    return nullptr;

  _impl->meshRenderer->setMaterials({material});

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  if (_impl->renderer.width() != size || _impl->renderer.height() != size)
    _impl->renderer.setSize(size, size);
  _impl->renderer.setClearColor(PhColor::Transparent);
  const bool ok = _impl->renderer.render(*_impl->scene);
  const PhImage *frame = ok ? _impl->renderer.image() : nullptr;
  _impl->meshRenderer->setMaterials({});
  if (!frame || !frame->isValid())
    return nullptr;

  // Deep copy: the renderer's image is overwritten by the next render.
  auto out = std::make_shared<PhImage>(frame->width(), frame->height(),
                                       frame->format());
  std::memcpy(out->data(), frame->data(), frame->totalBytes());
  return out;
}
