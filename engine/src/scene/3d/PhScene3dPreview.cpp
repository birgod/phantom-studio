#include "scene/3d/PhScene3dPreview.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "math/PhAABB.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPreviewOrbit3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/PhScene3dRenderer.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/PhDropServer.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

namespace {

constexpr float kFovDegrees = 40.0f;
constexpr float kPi = std::numbers::pi_v<float>;
// Where the view starts: a 3/4 view from the front, above and to the right.
const PhVector3f kHomeDirection(1.0f, 0.75f, 1.0f);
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
  // What poses the model when a clip is open.
  PhAnimationComponent3d *animation = nullptr;
  PhPreviewOrbit3d orbit;
  PhScene3dRenderer renderer;

  void applyOrbit() {
    if (cameraNode)
      orbit.apply(*cameraNode);
  }

  bool setupScene(std::unique_ptr<PhNode3d> root);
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
  const PhVector3f center = (bounds.min + bounds.max) * 0.5f;
  const float distance = radius / std::sin(fovRadians * 0.5f) * 1.05f;
  const float nearPlane = std::max(distance - radius * 2.0f, distance * 0.01f);
  const float farPlane = distance + radius * 4.0f;
  orbit.frame(center, distance, kHomeDirection);

  auto *builtCameraNode = scn.getRootNode()->createChild("PreviewCamera");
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

// Frame `root`'s bounds and build the camera; the scene takes `root` (and
// destroys it on failure too).
bool PhScene3dPreview::Impl::setupScene(std::unique_ptr<PhNode3d> root) {
  auto builtScene = std::make_unique<PhScene3d>();
  PhNode3d *placed = builtScene->getRootNode()->addChild(std::move(root));
  if (!addFramingCamera(*builtScene, placed))
    return false;
  scene = std::move(builtScene);
  return true;
}

bool PhScene3dPreview::open(const std::string &sourcePath) {
  close();

  // A plugin's whole-file importer wins over the container, as it does on a
  // drop: an MJCF container publishes only visuals, and the node tree comes
  // from the importer.
  if (auto *drops = PhEngine::getInstance().findSubsystem<PhDropServer>()) {
    if (auto root = drops->importFile3d(sourcePath))
      return _impl->setupScene(std::move(root));
    // The importer owns the format and has said why it failed. No codec reads
    // it, so the container would only blame a plugin that is in fact loaded.
    const std::string extension =
        PhFilePath::toUtf8(PhFilePath::fromUtf8(sourcePath).extension());
    if (drops->hasFileImporter3d(extension.substr(extension.starts_with('.'))))
      return false;
  }

  // Private container: nothing is published into the shared resource server.
  auto container = PhSceneContainer3dResource::createFor(sourcePath);
  if (!container->loadSource(sourcePath))
    return false;

  auto root = PhScene3dArchive::instantiateContainer(*container);
  if (!root)
    return false;
  if (!_impl->setupScene(std::move(root)))
    return false;
  _impl->container = std::move(container);
  return true;
}

bool PhScene3dPreview::openMesh(std::shared_ptr<PhMesh3dResource> mesh) {
  close();
  if (!mesh)
    return false;

  auto node = std::make_unique<PhNode3d>("PreviewMesh");
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
  node->addComponent(std::move(meshComp));
  auto meshRenderer = std::make_shared<PhMeshRendererComponent3d>();
  // Neutral material so the shape reads regardless of the source's materials.
  auto clay = std::make_shared<PhPbrMaterial3dResource>();
  clay->setBaseColor(kClayColor);
  meshRenderer->setMaterials({std::move(clay)});
  node->addComponent(std::move(meshRenderer));
  return _impl->setupScene(std::move(node));
}

bool PhScene3dPreview::openScene(const std::string &scenePath) {
  close();

  auto scn = std::make_unique<PhScene3d>();
  auto &engine = PhEngine::getInstance();
  // Fresh ids: this copy is throwaway and must not claim the ids of the same
  // scene open in the editor -- both would register under them, and closing the
  // preview would take the live entries with it.
  if (!PhScene3dArchive::instantiateSceneFromFile(
          *scn, scenePath, engine.findSubsystem<PhResourceServer>(),
          engine.findSubsystem<PhAssetServer>()))
    return false;

  // Keep the scene's own camera when it has one; otherwise frame everything.
  if (!scn->getRuntimeCamera() &&
      !_impl->addFramingCamera(*scn, scn->getRootNode()))
    return false;
  _impl->scene = std::move(scn);
  return true;
}

bool PhScene3dPreview::openAnimation(
    const PhSceneContainer3dResource &container,
    std::shared_ptr<PhAnimationClipResource> clip) {
  close();
  if (!clip)
    return false;
  // Framing reads the geometry, which may have been let go while unused.
  for (const auto &entry : container.getMeshes())
    entry.mesh->load();
  auto root = PhScene3dArchive::instantiateContainer(container);
  if (!root)
    return false;
  // A model with animations already plays its first; a clip from elsewhere
  // needs a player of its own.
  auto *animation = root->getComponent<PhAnimationComponent3d>();
  if (!animation) {
    auto added = std::make_shared<PhAnimationComponent3d>();
    animation = added.get();
    root->addComponent(std::move(added));
  }
  animation->setClipResource(PhRef<PhAnimationClipResource>(std::move(clip)));
  if (!_impl->setupScene(std::move(root)))
    return false;
  _impl->animation = animation;
  setAnimationTime(0.0);
  return true;
}

bool PhScene3dPreview::isOpen() const { return _impl->scene != nullptr; }

void PhScene3dPreview::close() {
  _impl->cameraNode = nullptr;
  _impl->animation = nullptr;
  _impl->scene.reset();
  _impl->container.reset();
}

void PhScene3dPreview::rotate(float yaw, float pitch) {
  _impl->orbit.rotate(yaw, pitch);
  _impl->applyOrbit();
}

void PhScene3dPreview::resetView() {
  _impl->orbit.reset();
  _impl->applyOrbit();
}

double PhScene3dPreview::animationDuration() const {
  return _impl->animation ? _impl->animation->player().duration() : 0.0;
}

void PhScene3dPreview::setAnimationTime(double seconds) {
  if (!_impl->animation || !_impl->scene)
    return;
  _impl->animation->setTime(seconds);
  _impl->animation->evaluateNow();
  // Nothing ticks this scene: skins bend where a step would bend them.
  _impl->scene->updateContent();
}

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
