#include "scene/3d/PhScene3dPreview.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "graph/run/PhGraphParts.hpp"
#include "math/PhAABB.hpp"
#include "os/PhFilePath.hpp"
#include "render/PhParticleSystem.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "resource/graph/PhParticleGraphResource.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPreviewOrbit3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/PhScene3dRenderer.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhGeometryGraphComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/3d/components/PhSolidComponent3d.hpp"
#include "scene/PhDropServer.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
#include <thread>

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

// Particles are seen level: up is where fire and smoke go.
const PhVector3f kParticleDirection(0.25f, 0.2f, 1.0f);
const PhColor kParticleGround(0.012f, 0.012f, 0.014f, 1.0f);
constexpr int kMostCatchUps = 16;

// Where most of the particles are, with the emitter. The few that fly furthest
// would make the rest too small to see. One of size 1 is `unit` across.
PhAABB particleBounds(const std::vector<PhParticleSystem::Particle> &alive,
                      float unit) {
  PhAABB bounds;
  bounds.expand(PhVector3f::Zero());
  if (alive.empty()) {
    bounds.expand(PhVector3f::UnitY());
    return bounds;
  }
  PhVector3f low, high;
  float size = 0.0f;
  for (const auto &particle : alive)
    size = std::max(size, particle.size * unit);
  std::vector<float> along(alive.size());
  for (int axis = 0; axis < 3; ++axis) {
    std::ranges::transform(alive, along.begin(), [axis](const auto &particle) {
      return particle.position[axis];
    });
    std::ranges::sort(along);
    const size_t outside = along.size() / 20;
    low[axis] = along[outside] - size * 0.5f;
    high[axis] = along[along.size() - 1 - outside] + size * 0.5f;
  }
  bounds.expand(low);
  bounds.expand(high);
  return bounds;
}

void expandWorldBounds(PhNode3d *node, PhAABB &out) {
  if (!node)
    return;
  for (auto *meshComp : node->getComponents<PhMeshComponent3d>()) {
    PhMesh3dResource *mesh = PhMeshModifierComponent3d::resultOn(*node);
    if (!mesh)
      mesh = meshComp->mesh().get();
    if (!mesh)
      continue;
    const PhAABB &local = mesh->localBounds();
    if (!local.isValid())
      continue;
    const PhMatrix4f world = node->worldMatrix();
    for (int i = 0; i < 8; ++i) {
      const PhVector3f corner(i & 1 ? local.max.x() : local.min.x(),
                              i & 2 ? local.max.y() : local.min.y(),
                              i & 4 ? local.max.z() : local.min.z());
      const PhVector4f p(world *
                         PhVector4f(corner.x(), corner.y(), corner.z(), 1.0f));
      out.expand(PhVector3f(p(0), p(1), p(2)));
    }
  }
  for (const auto *solid : node->getComponents<PhSolidComponent3d>())
    if (const PhAABB box = solid->worldBox(); box.isValid()) {
      out.expand(box.min);
      out.expand(box.max);
    }
  for (auto *child : node->children())
    expandWorldBounds(child, out);
}

// A model's lights are for the stage it was made on: here they would leave most
// of what is opened too dark to see, or too bright.
void removeLights(PhNode3d &node) {
  for (auto *light : node.getComponents<PhLightComponent3d>())
    node.removeComponent(light);
  for (auto *child : node.children())
    removeLights(*child);
}

// The model a container holds, to be looked at.
std::unique_ptr<PhNode3d> modelOf(const PhSceneContainer3dResource &container) {
  auto root = PhScene3dArchive::instantiateContainer(container);
  if (root)
    removeLights(*root);
  return root;
}

} // namespace

struct PhScene3dPreview::Impl {
  std::shared_ptr<PhSceneContainer3dResource> container;
  std::unique_ptr<PhScene3d> scene;
  PhNode3d *cameraNode = nullptr;
  // What poses the model when a clip is open.
  PhAnimationComponent3d *animation = nullptr;
  // What sends the particles out when they are open, and what of.
  PhParticleComponent3d *emitter = nullptr;
  std::shared_ptr<PhParticleResource> particles;
  // The lookup tables of their graph, in use while they are open.
  std::map<std::string, PhLease<PhColorLutResource>> luts;
  bool isSolid = false; // it is a solid's that is open
  std::shared_ptr<PhGeometryGraphResource> solidGraph;
  // What makes a geometry when that is open, and the mesh it is on.
  PhGeometryGraphComponent3d *geometry = nullptr;
  PhMeshComponent3d *geometryMesh = nullptr;
  std::shared_ptr<PhGeometryGraphResource> geometryGraph;
  // The graph it was looked at for whether it starts from a mesh.
  std::shared_ptr<const PhInlinedGraph> geometryModel;
  const PhMesh3d *framed = nullptr;
  PhAABB framedBounds;
  PhPreviewOrbit3d orbit;
  PhScene3dRenderer renderer;

  void applyOrbit() {
    if (cameraNode)
      orbit.apply(*cameraNode);
  }

  bool setupScene(std::unique_ptr<PhNode3d> root);
  // Frame `boundsRoot`'s geometry with a fresh camera added to `scn`.
  bool addFramingCamera(PhScene3d &scn, PhNode3d *boundsRoot);
  PhCameraComponent3d &addCamera(PhScene3d &scn);
  void frame(const PhAABB &bounds, const PhVector3f &direction,
             PhCameraComponent3d &camera);
  float setLens(const PhAABB &bounds, PhCameraComponent3d &camera);
  void frameParticles();
  void stepGeometry(double seconds);
};

PhScene3dPreview::PhScene3dPreview() : _impl(std::make_unique<Impl>()) {}

PhScene3dPreview::~PhScene3dPreview() = default;

bool PhScene3dPreview::Impl::addFramingCamera(PhScene3d &scn,
                                              PhNode3d *boundsRoot) {
  PhAABB bounds;
  expandWorldBounds(boundsRoot, bounds);
  if (!bounds.isValid())
    return false;
  frame(bounds, kHomeDirection, addCamera(scn));
  return true;
}

PhCameraComponent3d &PhScene3dPreview::Impl::addCamera(PhScene3d &scn) {
  auto *builtCameraNode = scn.rootNode()->createChild("PreviewCamera");
  auto camera = std::make_shared<PhCameraComponent3d>();
  builtCameraNode->addComponent(camera);
  // Square, drawn at whatever size the thumbnail is: only the shape matters.
  camera->setResolution({1, 1});
  scn.setRuntimeCamera(camera.get());
  cameraNode = builtCameraNode;
  return *camera;
}

void PhScene3dPreview::Impl::frame(const PhAABB &bounds,
                                   const PhVector3f &direction,
                                   PhCameraComponent3d &camera) {
  orbit.frame((bounds.min + bounds.max) * 0.5f, setLens(bounds, camera),
              direction);
  applyOrbit();
}

// How far off all of `bounds` is seen.
float PhScene3dPreview::Impl::setLens(const PhAABB &bounds,
                                      PhCameraComponent3d &camera) {
  const float radius = std::max((bounds.max - bounds.min).norm() * 0.5f, 1e-3f);
  constexpr float fovRadians = kFovDegrees * (kPi / 180.0f);
  // Fit the bounding sphere in the vertical fov, with a little margin.
  const float distance = radius / std::sin(fovRadians * 0.5f) * 1.05f;
  const float nearPlane = std::max(distance - radius * 2.0f, distance * 0.01f);
  const float farPlane = distance + radius * 4.0f;
  camera.setPerspective(kFovDegrees, nearPlane, farPlane);
  return distance;
}

// Follows the graph, and what it makes.
void PhScene3dPreview::Impl::stepGeometry(double seconds) {
  if (const auto model = geometryGraph->whole(); model != geometryModel) {
    geometryModel = model;
    const bool startsFromMesh =
        model && PhGeometryGraphResource::startsFromMesh(model->model);
    if (startsFromMesh != static_cast<bool>(geometryMesh->mesh()))
      geometryMesh->setMesh(PhRef<PhMesh3dResource>(
          startsFromMesh ? std::make_shared<PhMesh3dResource>(
                               PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1))
                         : nullptr));
  }
  scene->advanceContent(seconds);
  const PhMesh3dResource *drawn = geometryMesh->drawnMesh();
  const auto mesh = drawn ? drawn->mesh() : nullptr;
  if (!mesh || !mesh->isValid() || mesh.get() == framed)
    return;
  const bool isFirst = !framed;
  framed = mesh.get();
  const PhAABB &bounds = mesh->localBounds();
  const float size = (bounds.max - bounds.min).norm();
  const float before = (framedBounds.max - framedBounds.min).norm();
  if (!isFirst && size < before * 1.3f && size > before * 0.5f &&
      ((bounds.min + bounds.max) - (framedBounds.min + framedBounds.max))
              .norm() < before * 0.5f)
    return;
  framedBounds = bounds;
  if (isFirst)
    return frame(bounds, kHomeDirection, *scene->runtimeCamera());
  orbit.aim((bounds.min + bounds.max) * 0.5f,
            setLens(bounds, *scene->runtimeCamera()));
  applyOrbit();
}

void PhScene3dPreview::Impl::frameParticles() {
  std::vector<PhParticleSystem::Particle> alive;
  {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    alive = emitter->system().read();
  }
  float unit = 1.0f;
  if (const auto mesh = particles->mesh().shared())
    if (const PhAABB &bounds = mesh->localBounds(); bounds.isValid())
      unit = (bounds.max - bounds.min).norm();
  frame(particleBounds(alive, unit), kParticleDirection,
        *scene->runtimeCamera());
}

// Frame `root`'s bounds and build the camera; the scene takes `root` (and
// destroys it on failure too).
bool PhScene3dPreview::Impl::setupScene(std::unique_ptr<PhNode3d> root) {
  auto builtScene = std::make_unique<PhScene3d>();
  PhNode3d *placed = builtScene->rootNode()->addChild(std::move(root));
  if (!addFramingCamera(*builtScene, placed))
    return false;
  scene = std::move(builtScene);
  return true;
}

bool PhScene3dPreview::open(const std::string &sourcePath,
                            const std::map<std::string, PhVariant> &variants) {
  close();

  // A plugin's whole-file importer wins over the container, as it does on a
  // drop: an MJCF container publishes only visuals, and the node tree comes
  // from the importer.
  if (auto *drops = PhEngine::instance().findSubsystem<PhDropServer>()) {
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
  container->setVariants(variants);
  if (!container->loadSource(sourcePath))
    return false;

  auto root = modelOf(*container);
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
  auto &engine = PhEngine::instance();
  // Fresh ids: this copy is throwaway and must not claim the ids of the same
  // scene open in the editor -- both would register under them, and closing the
  // preview would take the live entries with it.
  if (!PhScene3dArchive::instantiateSceneFromFile(
          *scn, scenePath, engine.findSubsystem<PhResourceServer>(),
          engine.findSubsystem<PhAssetServer>()))
    return false;

  // Keep the scene's own camera when it has one; otherwise frame everything.
  if (!scn->runtimeCamera() && !_impl->addFramingCamera(*scn, scn->rootNode()))
    return false;
  _impl->scene = std::move(scn);
  return true;
}

bool PhScene3dPreview::openNodes(std::unique_ptr<PhNode3d> root) {
  close();
  if (!root)
    return false;
  auto scene = std::make_unique<PhScene3d>();
  PhNode3d *placed = scene->rootNode()->addChild(std::move(root));
  // Some make the shape they show, a text its letters, as they are updated.
  scene->load();
  {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    scene->updateContent();
  }
  if (!_impl->addFramingCamera(*scene, placed))
    return false;
  _impl->scene = std::move(scene);
  return true;
}

bool PhScene3dPreview::openAnimation(
    const PhSceneContainer3dResource &container,
    std::shared_ptr<PhAnimationClipResource> clip) {
  close();
  if (!clip)
    return false;
  // Framing reads the geometry, which may have been let go while unused.
  for (const auto &entry : container.meshes())
    entry.mesh->load();
  auto root = modelOf(container);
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
  animation->setClip(PhRef<PhAnimationResource>(std::move(clip)));
  if (!_impl->setupScene(std::move(root)))
    return false;
  _impl->animation = animation;
  setTime(0.0);
  return true;
}

bool PhScene3dPreview::openParticles(
    std::shared_ptr<PhParticleResource> particles) {
  close();
  if (!particles)
    return false;
  auto scene = std::make_unique<PhScene3d>();
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(particles));
  scene->rootNode()->createChild("PreviewEmitter")->addComponent(emitter);
  _impl->addCamera(*scene);
  _impl->emitter = emitter.get();
  _impl->particles = std::move(particles);
  _impl->scene = std::move(scene);
  setTime(stillTime());
  _impl->frameParticles();
  return true;
}

bool PhScene3dPreview::openParticleGraph(
    std::shared_ptr<PhParticleGraphResource> graph) {
  if (!graph) {
    close();
    return false;
  }
  PhParticleSettings settings;
  settings.rate = 2000.0f;
  settings.lifetime = PhVector2f(1.5f, 3.0f);
  settings.shape = PhParticleShape::Sphere;
  settings.shapeSize = PhVector3f(0.5f, 0.5f, 0.5f);
  settings.speed = PhVector2f(0.0f, 0.0f);
  settings.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  settings.size = PhVector2f(0.02f, 0.03f);
  auto particles = std::make_shared<PhParticleResource>();
  particles->setSettings(settings);
  particles->setGraph(PhRef<PhParticleGraphResource>(std::move(graph)));
  return openParticles(std::move(particles));
}

bool PhScene3dPreview::openSolid(
    std::shared_ptr<PhGeometryGraphResource> graph) {
  close();
  if (!graph)
    return false;
  auto scene = std::make_unique<PhScene3d>();
  auto solid = std::make_shared<PhSolidComponent3d>();
  solid->setGraph(PhRef<PhGeometryGraphResource>(graph));
  scene->rootNode()->createChild("PreviewSolid")->addComponent(solid);
  // On the middle of its box: a shape seldom fills that.
  PhAABB middle;
  middle.expand(solid->size() * -0.3f);
  middle.expand(solid->size() * 0.3f);
  _impl->frame(middle, kHomeDirection, _impl->addCamera(*scene));
  _impl->scene = std::move(scene);
  _impl->isSolid = true;
  _impl->solidGraph = std::move(graph);
  return true;
}

bool PhScene3dPreview::openGeometry(
    std::shared_ptr<PhGeometryGraphResource> graph) {
  close();
  if (!graph)
    return false;
  auto scene = std::make_unique<PhScene3d>();
  PhNode3d *node = scene->rootNode()->createChild("PreviewGeometry");
  auto mesh = std::make_shared<PhMeshComponent3d>();
  node->addComponent(mesh);
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  auto clay = std::make_shared<PhPbrMaterial3dResource>();
  clay->setBaseColor(kClayColor);
  // A sheet has two sides, and is looked at from either.
  clay->setDoubleSided(true);
  renderer->setMaterials({std::move(clay)});
  node->addComponent(std::move(renderer));
  auto geometry = std::make_shared<PhGeometryGraphComponent3d>();
  geometry->look({});
  geometry->setGraph(PhRef<PhGeometryGraphResource>(graph));
  node->addComponent(geometry);
  PhAABB cube;
  cube.expand(PhVector3f(-0.5f, -0.5f, -0.5f));
  cube.expand(PhVector3f(0.5f, 0.5f, 0.5f));
  _impl->frame(cube, kHomeDirection, _impl->addCamera(*scene));
  _impl->scene = std::move(scene);
  _impl->geometry = geometry.get();
  _impl->geometryMesh = mesh.get();
  _impl->geometryGraph = std::move(graph);
  return true;
}

bool PhScene3dPreview::openGeometryGraph(
    std::shared_ptr<PhGeometryGraphResource> graph) {
  if (graph && PhGeometryGraphResource::hasGeometry(graph->model()))
    return openGeometry(std::move(graph));
  return openSolid(std::move(graph));
}

PhGeometryGraphComponent3d *PhScene3dPreview::geometry() const {
  return _impl->geometry;
}

bool PhScene3dPreview::settle(std::chrono::milliseconds timeout) {
  if (!_impl->scene)
    return false;
  if (_impl->isSolid) {
    const auto graph = _impl->solidGraph;
    return graph && graph->waitBuilt(timeout) && graph->program();
  }
  if (!_impl->geometry)
    return true;
  const auto until = std::chrono::steady_clock::now() + timeout;
  for (setTime(0.0); _impl->geometry->isWorking(); setTime(0.0)) {
    if (std::chrono::steady_clock::now() >= until)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const PhMesh3dResource *drawn = _impl->geometryMesh->drawnMesh();
  return drawn && drawn->mesh() && drawn->mesh()->isValid();
}

bool PhScene3dPreview::isOpen() const { return _impl->scene != nullptr; }

void PhScene3dPreview::close() {
  _impl->cameraNode = nullptr;
  _impl->animation = nullptr;
  _impl->emitter = nullptr;
  _impl->particles.reset();
  _impl->luts.clear();
  _impl->isSolid = false;
  _impl->solidGraph.reset();
  _impl->geometry = nullptr;
  _impl->geometryMesh = nullptr;
  _impl->geometryGraph.reset();
  _impl->geometryModel.reset();
  _impl->framed = nullptr;
  _impl->scene.reset();
  _impl->container.reset();
}

void PhScene3dPreview::rotate(float yaw, float pitch) {
  _impl->orbit.rotate(yaw, pitch);
  _impl->applyOrbit();
}

void PhScene3dPreview::resetView() {
  if (_impl->emitter)
    _impl->frameParticles();
  _impl->orbit.reset();
  _impl->applyOrbit();
}

double PhScene3dPreview::duration() const {
  if (_impl->particles) {
    const auto settings = _impl->particles->settings();
    const double life = settings->lifetime.maxCoeff();
    return std::max(settings->rate > 0.0f ? life * 2.0 : life, 1.0);
  }
  return _impl->animation ? _impl->animation->length() : 0.0;
}

double PhScene3dPreview::stillTime() const {
  if (!_impl->particles)
    return 0.0;
  const auto settings = _impl->particles->settings();
  // A burst alone is gone by then: while all of it is still there.
  return settings->rate > 0.0f ? settings->lifetime.maxCoeff()
                               : settings->lifetime.minCoeff() * 0.5;
}

void PhScene3dPreview::setTime(double seconds) {
  if (!_impl->scene)
    return;
  if (_impl->animation) {
    _impl->animation->setTime(seconds);
    _impl->animation->evaluateNow();
    // Nothing ticks this scene: skins bend where a step would bend them.
    _impl->scene->advanceContent(seconds);
    return;
  }
  if (_impl->isSolid) {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    _impl->scene->advanceContent(seconds);
    return;
  }
  if (_impl->geometry) {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    _impl->stepGeometry(seconds);
    return;
  }
  if (!_impl->emitter)
    return;
  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  // Nothing prepares this scene's textures either.
  if (const auto texture = _impl->particles->texture().shared()) {
    texture->load();
    texture->prepareGpuResources();
  }
  const auto given = _impl->particles->graphInputs().given();
  for (const auto &[name, texture] : given->textures)
    if (texture) {
      texture->load();
      texture->prepareGpuResources();
    }
  for (const auto &[name, lut] : given->luts)
    if (auto &use = _impl->luts[name]; use.shared() != lut)
      use = PhLease(lut);
  // Emitted for as long as the preview shows, so a burst comes again with it.
  _impl->emitter->setEmitDuration(duration());
  _impl->emitter->seek(seconds);
  // A moment far from the last takes more steps than one frame may.
  for (int i = 0; i < kMostCatchUps; ++i) {
    _impl->scene->advanceContent(seconds);
    if (!_impl->emitter->hasLiveContent())
      break;
  }
}

std::shared_ptr<PhImage> PhScene3dPreview::render(int size) {
  if (!isOpen() || size <= 0)
    return nullptr;

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  if (_impl->renderer.width() != size || _impl->renderer.height() != size)
    _impl->renderer.setSize(size, size);
  _impl->renderer.setClearColor(_impl->emitter ? kParticleGround
                                               : PhColor::Transparent);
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
