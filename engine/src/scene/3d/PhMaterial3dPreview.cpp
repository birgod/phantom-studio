#include "PhMaterial3dPreview.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhImage.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhPrimitiveMesh3d.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneRuntime.hpp"
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

namespace {
constexpr float kFovDegrees = 40.0f;
constexpr float kSphereRadius = 0.5f;
} // namespace

struct PhMaterial3dPreview::Impl {
  std::unique_ptr<PhScene3d> scene;
  std::shared_ptr<PhMesh3dResource> sphere;
  PhMeshRendererComponent3d *meshRenderer = nullptr;
  PhScene3dRenderer renderer;

  bool ensureScene() {
    if (scene)
      return true;
    auto sphereMesh = PhPrimitiveMesh3d::createSphere(kSphereRadius, 48, 24);
    if (!sphereMesh)
      return false;

    auto builtScene = std::make_unique<PhScene3d>();
    auto *sphereNode = new PhNode3d("PreviewSphere");
    builtScene->getRootNode()->addChild(sphereNode);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhSharedRef<PhMesh3dResource>(sphereMesh));
    sphereNode->addComponent(std::move(meshComp));
    auto mr = std::make_shared<PhMeshRendererComponent3d>();
    sphereNode->addComponent(mr);

    constexpr float fovRadians =
        kFovDegrees * (std::numbers::pi_v<float> / 180.0f);
    const float distance = kSphereRadius / std::sin(fovRadians * 0.5f) * 1.15f;
    auto *cameraNode = new PhNode3d("PreviewCamera");
    builtScene->getRootNode()->addChild(cameraNode);
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition(
        PhVector3f(0.25f, 0.2f, 1.0f).normalized() * distance);
    cameraNode->transform().lookAt(PhVector3f::Zero());
    // Square, drawn at whatever size the thumbnail is: only the shape matters.
    camera->setResolution({1, 1});
    camera->setPerspective(kFovDegrees, distance * 0.1f,
                           distance + kSphereRadius * 4.0f);
    builtScene->setRuntimeCamera(camera.get());

    scene = std::move(builtScene);
    sphere = std::move(sphereMesh);
    meshRenderer = mr.get();
    return true;
  }
};

PhMaterial3dPreview::PhMaterial3dPreview() : _impl(std::make_unique<Impl>()) {}

PhMaterial3dPreview::~PhMaterial3dPreview() = default;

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
