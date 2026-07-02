#include "PhScene3dThumbnailProvider.hpp"
#include "PhAABB.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhImage.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhSceneRuntime.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

namespace {

constexpr float kFovDegrees = 40.0f;

void expandWorldBounds(PhNode3d *node, PhAABB &out) {
  if (!node)
    return;
  for (auto *renderer : node->getComponents<PhMeshRendererComponent3d>()) {
    PhMesh3dResource *mesh = renderer->getMesh().get();
    if (!mesh)
      continue;
    const PhAABB &local = mesh->getLocalBounds();
    if (!local.isValid())
      continue;
    const PhMatrix4f world = node->getWorldMatrix();
    for (int i = 0; i < 8; ++i) {
      const PhVector3f corner(i & 1 ? local.max.x() : local.min.x(),
                              i & 2 ? local.max.y() : local.min.y(),
                              i & 4 ? local.max.z() : local.min.z());
      const PhVector4f p(world *
                         PhVector4f(corner.x(), corner.y(), corner.z(), 1.0f));
      out.expand(PhVector3f(p(0), p(1), p(2)));
    }
  }
  for (auto *child : node->getChildren())
    expandWorldBounds(child, out);
}

} // namespace

// The renderer (and its GPU targets) is reused across jobs; the provider only
// ever runs on the single thumbnail worker thread.
struct PhScene3dThumbnailProvider::Impl {
  PhScene3dRenderer renderer;
};

PhScene3dThumbnailProvider::PhScene3dThumbnailProvider()
    : _impl(std::make_unique<Impl>()) {}

PhScene3dThumbnailProvider::~PhScene3dThumbnailProvider() = default;

bool PhScene3dThumbnailProvider::canHandle(const std::string &typeName) const {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getType<PhSceneContainer3dResource>();
  return ti && base && ti->isDerivedFrom(base);
}

std::shared_ptr<PhImage>
PhScene3dThumbnailProvider::generate(const PhAsset &asset,
                                     const std::string &sourcePath, int size) {
  // Private container: nothing is published into the shared resource server.
  auto container = std::make_shared<PhSceneContainer3dResource>();
  if (!container->loadFromFile(sourcePath))
    return nullptr;

  PhNode3d *root = PhScene3dArchive::instantiateContainer(*container);
  if (!root)
    return nullptr;

  PhScene3d scene;
  scene.getRootNode()->addChild(root);

  PhAABB bounds;
  expandWorldBounds(root, bounds);
  if (!bounds.isValid())
    return nullptr;

  const PhVector3f center = (bounds.min + bounds.max) * 0.5f;
  const float radius = std::max((bounds.max - bounds.min).norm() * 0.5f, 1e-3f);
  constexpr float fovRadians =
      kFovDegrees * (std::numbers::pi_v<float> / 180.0f);
  // Fit the bounding sphere in the vertical fov, with a little margin.
  const float distance = radius / std::sin(fovRadians * 0.5f) * 1.05f;

  auto *cameraNode = new PhNode3d("ThumbnailCamera");
  scene.getRootNode()->addChild(cameraNode);
  auto camera = std::make_shared<PhCameraComponent3d>();
  cameraNode->addComponent(camera);
  cameraNode->transform().setPosition(
      center + PhVector3f(1.0f, 0.75f, 1.0f).normalized() * distance);
  cameraNode->transform().lookAt(center);
  camera->setPerspective(kFovDegrees, 1.0f,
                         std::max(distance - radius * 2.0f, distance * 0.01f),
                         distance + radius * 4.0f);
  scene.setRuntimeCamera(camera.get());

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  if (_impl->renderer.width() != size || _impl->renderer.height() != size)
    _impl->renderer.setSize(size, size);
  _impl->renderer.setClearColor(PhColor::Transparent);
  if (!_impl->renderer.render(scene))
    return nullptr;
  const PhImage *frame = _impl->renderer.image();
  if (!frame || !frame->isValid())
    return nullptr;

  // Deep copy: the renderer's image is overwritten by the next job.
  auto out = std::make_shared<PhImage>(frame->width(), frame->height(),
                                       frame->format());
  std::memcpy(out->data(), frame->data(), frame->totalBytes());
  return out;
}
