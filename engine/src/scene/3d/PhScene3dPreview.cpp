#include "PhScene3dPreview.hpp"
#include "PhAABB.hpp"
#include "PhAssetServer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhDropServer.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhPbrMaterial3dResource.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhSceneRuntime.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

namespace {

constexpr float kFovDegrees = 40.0f;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kMaxPitch = kPi * 0.49f;
// Clay: what the preview puts an unknown mesh on. A white albedo under the
// default headlight lands the whole surface high on the tone curve, where the
// remaining contrast is too small to model the shape -- the point of the
// preview -- so the neutral material is a mid grey, as every DCC's shape
// preview is.
const PhColor kClayColor(0.6f, 0.6f, 0.6f, 1.0f);

void expandWorldBounds(PhNode3d *node, PhAABB &out) {
  if (!node)
    return;
  for (auto *meshComp : node->getComponents<PhMeshComponent3d>()) {
    PhMesh3dResource *mesh = meshComp->getMesh().get();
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

struct PhScene3dPreview::Impl {
  std::shared_ptr<PhSceneContainer3dResource> container;
  std::unique_ptr<PhScene3d> scene;
  PhNode3d *cameraNode = nullptr;
  PhVector3f center = PhVector3f::Zero();
  float distance = 1.0f;
  float nearPlane = 0.01f;
  float farPlane = 10.0f;
  // Default 3/4 view direction (1, 0.75, 1).
  float yaw = kPi * 0.25f;
  float pitch = 0.4877f; // asin(0.75 / |(1, 0.75, 1)|)
  PhScene3dRenderer renderer;

  void applyOrbit() {
    if (!cameraNode)
      return;
    const PhVector3f direction(std::cos(pitch) * std::sin(yaw), std::sin(pitch),
                               std::cos(pitch) * std::cos(yaw));
    cameraNode->transform().setPosition(center + direction * distance);
    cameraNode->transform().lookAt(center);
  }

  bool setupScene(PhNode3d *root);
  // Frame `boundsRoot`'s geometry with a fresh camera added to `scn`.
  bool addFramingCamera(PhScene3d &scn, PhNode3d *boundsRoot);
};

PhScene3dPreview::PhScene3dPreview() : _impl(std::make_unique<Impl>()) {}

PhScene3dPreview::~PhScene3dPreview() = default;

bool PhScene3dPreview::Impl::addFramingCamera(PhScene3d &scn,
                                              PhNode3d *boundsRoot) {
  PhAABB bounds;
  expandWorldBounds(boundsRoot, bounds);
  if (!bounds.isValid())
    return false;

  const float radius = std::max((bounds.max - bounds.min).norm() * 0.5f, 1e-3f);
  constexpr float fovRadians = kFovDegrees * (kPi / 180.0f);
  // Fit the bounding sphere in the vertical fov, with a little margin.
  center = (bounds.min + bounds.max) * 0.5f;
  distance = radius / std::sin(fovRadians * 0.5f) * 1.05f;
  nearPlane = std::max(distance - radius * 2.0f, distance * 0.01f);
  farPlane = distance + radius * 4.0f;

  auto *builtCameraNode = new PhNode3d("PreviewCamera");
  scn.getRootNode()->addChild(builtCameraNode);
  auto camera = std::make_shared<PhCameraComponent3d>();
  builtCameraNode->addComponent(camera);
  // Square, drawn at whatever size the thumbnail is: only the shape matters.
  camera->setResolution({1, 1});
  camera->setPerspective(kFovDegrees, nearPlane, farPlane);
  scn.setRuntimeCamera(camera.get());
  cameraNode = builtCameraNode;
  applyOrbit();
  return true;
}

// Frame `root`'s bounds and build the camera; takes ownership of `root` via
// the scene (deleted on failure too).
bool PhScene3dPreview::Impl::setupScene(PhNode3d *root) {
  auto builtScene = std::make_unique<PhScene3d>();
  builtScene->getRootNode()->addChild(root);
  if (!addFramingCamera(*builtScene, root))
    return false;
  scene = std::move(builtScene);
  return true;
}

bool PhScene3dPreview::open(const std::string &sourcePath) {
  close();

  // A plugin's whole-file importer wins over the container, as it does on a
  // drop: an MJCF container publishes only visuals, and the node tree comes
  // from the importer.
  if (auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>()) {
    if (PhNode3d *root = drops->importFile3d(sourcePath))
      return _impl->setupScene(root);
    // The importer owns the format and has said why it failed. No codec reads
    // it, so the container would only blame a plugin that is in fact loaded.
    const std::string extension =
        PhFilePath::toUtf8(PhFilePath::fromUtf8(sourcePath).extension());
    if (drops->hasFileImporter3d(extension.substr(extension.starts_with('.'))))
      return false;
  }

  // Private container: nothing is published into the shared resource server.
  auto container = std::make_shared<PhSceneContainer3dResource>();
  if (!container->loadFromFile(sourcePath))
    return false;

  PhNode3d *root = PhScene3dArchive::instantiateContainer(*container);
  if (!root)
    return false;
  if (!_impl->setupScene(root))
    return false;
  _impl->container = std::move(container);
  return true;
}

bool PhScene3dPreview::openMesh(std::shared_ptr<PhMesh3dResource> mesh) {
  close();
  if (!mesh)
    return false;

  auto *node = new PhNode3d("PreviewMesh");
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhSharedRef<PhMesh3dResource>(std::move(mesh)));
  node->addComponent(std::move(meshComp));
  auto meshRenderer = std::make_shared<PhMeshRendererComponent3d>();
  // Neutral material so the shape reads regardless of the source's materials.
  auto clay = std::make_shared<PhPbrMaterial3dResource>();
  clay->setBaseColor(kClayColor);
  meshRenderer->setMaterials({std::move(clay)});
  node->addComponent(std::move(meshRenderer));
  return _impl->setupScene(node);
}

bool PhScene3dPreview::openScene(const std::string &scenePath) {
  close();

  auto scn = std::make_unique<PhScene3d>();
  auto &engine = PhEngine::getInstance();
  // Fresh ids: this copy is throwaway and must not claim the ids of the same
  // scene open in the editor -- both would register under them, and closing the
  // preview would take the live entries with it.
  if (!PhScene3dArchive::instantiateSceneFromFile(
          *scn, scenePath, engine.getSubsystem<PhResourceServer>(),
          engine.getSubsystem<PhAssetServer>()))
    return false;

  // Keep the scene's own camera when it has one; otherwise frame everything.
  if (!scn->getRuntimeCamera() &&
      !_impl->addFramingCamera(*scn, scn->getRootNode()))
    return false;
  _impl->scene = std::move(scn);
  return true;
}

bool PhScene3dPreview::isOpen() const { return _impl->scene != nullptr; }

void PhScene3dPreview::close() {
  _impl->cameraNode = nullptr;
  _impl->scene.reset();
  _impl->container.reset();
}

void PhScene3dPreview::setOrbit(float yaw, float pitch) {
  _impl->yaw = yaw;
  _impl->pitch = std::clamp(pitch, -kMaxPitch, kMaxPitch);
  _impl->applyOrbit();
}

float PhScene3dPreview::yaw() const { return _impl->yaw; }

float PhScene3dPreview::pitch() const { return _impl->pitch; }

std::shared_ptr<PhImage> PhScene3dPreview::render(int size) {
  if (!isOpen() || size <= 0)
    return nullptr;

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  if (_impl->renderer.width() != size || _impl->renderer.height() != size)
    _impl->renderer.setSize(size, size);
  _impl->renderer.setClearColor(PhColor::Transparent);
  if (!_impl->renderer.render(*_impl->scene))
    return nullptr;
  const PhImage *frame = _impl->renderer.image();
  if (!frame || !frame->isValid())
    return nullptr;

  // Deep copy: the renderer's image is overwritten by the next render.
  auto out = std::make_shared<PhImage>(frame->width(), frame->height(),
                                       frame->format());
  std::memcpy(out->data(), frame->data(), frame->totalBytes());
  return out;
}
