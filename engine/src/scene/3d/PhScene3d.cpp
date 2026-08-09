#include "PhScene3d.hpp"
#include "PhActuatorComponent3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhColliderComponent3d.hpp"
#include "PhCollisionShapeResource.hpp"
#include "PhComponent3d.hpp"
#include "PhCookieAtlas.hpp"
#include "PhCubeFace.hpp"
#include "PhDeformableComponent3d.hpp"
#include "PhEditorOverlayRenderer.hpp"
#include "PhEnvironmentComponent3d.hpp"
#include "PhEvent.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuTexture.hpp"
#include "PhGridRendererComponent3d.hpp"
#include "PhHash.hpp"
#include "PhJointComponent3d.hpp"
#include "PhJointCouplingComponent3d.hpp"
#include "PhLightComponent3d.hpp"
#include "PhLightSource3d.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhPanoramaRenderer.hpp"
#include "PhPanoramicCameraComponent3d.hpp"
#include "PhPanoramicProjectorComponent3d.hpp"
#include "PhPhysicsMaterialResource.hpp"
#include "PhPhysicsWorldComponent3d.hpp"
#include "PhProjection3d.hpp"
#include "PhProjectorComponent3d.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhRenderTextureResource.hpp"
#include "PhRigidBodyComponent3d.hpp"
#include "PhShadowAtlas.hpp"
#include "PhSkyboxRenderer.hpp"
#include "PhTendonComponent3d.hpp"
#include "PhTransformGizmoComponent3d.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <unordered_set>
#include <vector>

// What prepareLightMaps produced for one light, carried to the point where the
// frame's lighting is assembled.
struct ShadowAssignment {
  size_t lightIndex = 0;
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  float tileU = 0.0f;
  float tileV = 0.0f;
  float tileExtent = 1.0f;
};

// Where a source's projected image went in the cookie atlas.
struct CookieAssignment {
  size_t lightIndex = 0;
  PhVector3f tile = PhVector3f(0.0f, 0.0f, 1.0f);
};

struct PhScene3d::Impl {
  std::unique_ptr<PhNode3d> rootNode;
  PhCameraComponent3d *runtimeCamera = nullptr;

  PhColor clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  PhColor ambientLight = PhColor(0.1f, 0.1f, 0.1f, 1.0f);

  PhEditorOverlayRenderer overlayRenderer;
  PhSkyboxRenderer skyboxRenderer;
  PhShadowAtlas shadowAtlas;
  PhPanoramaRenderer panorama;
  PhCookieAtlas cookieAtlas;
  std::vector<ShadowAssignment> frameShadows;
  std::vector<CookieAssignment> frameCookies;
  // Which atlas tile each projector's occlusion map went to this frame.
  std::unordered_map<const PhProjectorComponent3d *, PhVector3f>
      frameProjectorTiles;
  std::unordered_map<const PhPanoramicProjectorComponent3d *, PhVector3f>
      framePanoramicTiles;
  // Everything the maps in the atlas were rendered from: the geometry, every
  // viewpoint's matrix, and the atlas's own shape. Equal means the atlas still
  // holds exactly what a re-render would produce, so the pass is skipped --
  // across the several views of one frame and across frames in which nothing
  // moved.
  uint64_t depthMapSignature = 0;
  bool depthMapsValid = false;
  // The environment resolved for this frame by prepareEnvironment(), valid
  // until the next call. Empty when the scene has none.
  PhEnvironmentRenderData frameEnvironment;
  bool hasFrameEnvironment = false;

  std::vector<PhComponent3d *> priorityHandlers;

  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhNode3d>> pendingDestroyNodes;
};

namespace {

bool isConstructibleComponentType(PhTypeInfo *type, PhTypeInfo *base) {
  return type && base && !type->isAbstract() && type->isDerivedFrom(base) &&
         type->getConstructorCount() > 0;
}

std::map<std::string, PhVariant> metadataMap(PhTypeInfo *type) {
  std::map<std::string, PhVariant> result;
  if (!type)
    return result;
  for (const auto &[key, value] : type->getAllMetadata())
    result[key] = value;
  return result;
}

PhVariant propertyDescriptor(const PhPropertyInfo *property) {
  std::map<std::string, PhVariant> item;
  if (!property)
    return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
  item["name"] = property->getName();
  item["type"] = property->getType() ? property->getType()->getName()
                                     : std::string("<unknown>");
  item["readOnly"] = property->isReadOnly();

  std::map<std::string, PhVariant> metadata;
  for (const auto &key : property->getMetadataKeys())
    metadata[key] = property->getMetadata(key);
  item["metadata"] =
      std::make_shared<std::map<std::string, PhVariant>>(std::move(metadata));
  return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
}

std::vector<PhVariant> propertyDescriptors(PhTypeInfo *type) {
  std::vector<PhVariant> result;
  if (!type)
    return result;
  result.reserve(type->getPropertyCount());
  for (size_t i = 0; i < type->getPropertyCount(); ++i)
    result.push_back(propertyDescriptor(type->getPropertyAt(i)));
  return result;
}

std::string componentDisplayName(PhTypeInfo *type) {
  if (type && type->hasMetadata("nodePreset"))
    return type->getMetadata("nodePreset").toString();
  return type ? type->getName() : std::string();
}

std::string componentCategory(PhTypeInfo *type) {
  if (type && type->hasMetadata("presetCategory"))
    return type->getMetadata("presetCategory").toString();
  return "General";
}

std::vector<std::string>
componentTypeNamesForBase(const std::string &baseName) {
  std::vector<std::string> names;
  auto *base = PhTypeRegistry::getTypeByName(baseName);
  if (!base)
    return names;
  // The base itself, when it can be built: a component that runs a script is
  // one of these with a script in its slot, and there is no separate class for
  // it to appear as.
  if (isConstructibleComponentType(base, base))
    names.push_back(base->getName());
  for (auto *type : PhTypeRegistry::getAllDerivedTypes(base))
    if (isConstructibleComponentType(type, base))
      names.push_back(type->getName());
  std::ranges::sort(names);
  return names;
}

std::map<std::string, PhVariant>
describeComponentTypeForBase(const std::string &baseName,
                             const std::string &typeName) {
  std::map<std::string, PhVariant> result;
  auto *base = PhTypeRegistry::getTypeByName(baseName);
  auto *type = PhTypeRegistry::getTypeByName(typeName);
  if (!isConstructibleComponentType(type, base))
    return result;

  result["typeName"] = type->getName();
  result["displayName"] = componentDisplayName(type);
  result["category"] = componentCategory(type);
  result["abstract"] = type->isAbstract();
  result["constructible"] = true;
  result["constructorCount"] =
      static_cast<int64_t>(type->getConstructorCount());
  result["propertyCount"] = static_cast<int64_t>(type->getPropertyCount());
  result["metadata"] =
      std::make_shared<std::map<std::string, PhVariant>>(metadataMap(type));
  result["properties"] =
      std::make_shared<std::vector<PhVariant>>(propertyDescriptors(type));
  return result;
}

std::vector<PhVariant>
componentTypeCatalogForBase(const std::string &baseName) {
  std::vector<PhVariant> catalog;
  for (const auto &typeName : componentTypeNamesForBase(baseName)) {
    auto description = describeComponentTypeForBase(baseName, typeName);
    if (!description.empty())
      catalog.emplace_back(std::make_shared<std::map<std::string, PhVariant>>(
          std::move(description)));
  }
  return catalog;
}

// `tiles` is where prepareLightMaps put each projector's occlusion map. A
// projector with no entry got no tile -- the atlas was full -- and is dropped
// rather than left reading whatever else is in that corner of the texture.
void collectProjectors(
    PhNode3d *node, PhScene3dRenderMode mode,
    const std::unordered_map<const PhProjectorComponent3d *, PhVector3f> &tiles,
    const std::unordered_map<const PhPanoramicProjectorComponent3d *,
                             PhVector3f> &panoramicTiles,
    float atlasTilesPerSide, std::vector<PhProjectorRenderData> &out) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (mode == PhScene3dRenderMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (auto *projector : node->getComponents<PhProjectorComponent3d>()) {
    if (!projector || !projector->isEnabled())
      continue;
    if (mode == PhScene3dRenderMode::Runtime &&
        projector->hasFlag(PhComponentFlag::EditorOnly))
      continue;

    const auto tile = tiles.find(projector);
    if (tile == tiles.end())
      continue;

    PhProjectorRenderData data;
    if (!projector->getRenderData(data))
      continue;
    data.occlusionTile = tile->second;
    out.push_back(data);
  }

  // A projector that covers every direction draws in the same pass; what it is
  // is a different shape, not a different kind of drawing.
  for (auto *projector :
       node->getComponents<PhPanoramicProjectorComponent3d>()) {
    if (!projector || !projector->isEnabled())
      continue;
    if (mode == PhScene3dRenderMode::Runtime &&
        projector->hasFlag(PhComponentFlag::EditorOnly))
      continue;

    const auto tile = panoramicTiles.find(projector);
    if (tile == panoramicTiles.end())
      continue;

    PhProjectorRenderData data;
    if (!projector->getRenderData(data))
      continue;
    data.occlusionTile = tile->second;
    data.atlasTilesPerSide = atlasTilesPerSide;
    out.push_back(data);
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectProjectors(node->getChild(i), mode, tiles, panoramicTiles,
                      atlasTilesPerSide, out);
}

// Every source that lights the scene, lamps and projectors alike, in document
// order. One list, so the index a source has here is the index its light has in
// the frame's lighting and the tile it was given in the atlas.
void collectLightSources(PhNode3d *node, PhScene3dRenderMode mode,
                         std::vector<PhLightSource3d *> &out) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (mode == PhScene3dRenderMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (auto *light : node->getComponents<PhLightSource3d>()) {
    if (!light || !light->isEnabled())
      continue;
    if (mode == PhScene3dRenderMode::Runtime &&
        light->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    out.push_back(light);
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectLightSources(node->getChild(i), mode, out);
}

// A scene with no light at all would render black, which is never what the
// author is looking at -- an unlit scene is one nobody has lit yet, not one
// deliberately lit to nothing. Every DCC viewport answers this the same way:
// light it from the camera until the scene says otherwise. Adding any light
// replaces this entirely.
// The camera's forward axis, taken from its node: the same +Z column the light
// gizmo and PhLightComponent3d::getRenderData use, so a headlight aims the way
// a light parented to the camera would. Recovering it from the view matrix
// would have to undo the z-flip getGpuViewMatrix applies, and a sign error
// there points the default light backwards and renders black.
PhVector3f cameraForwardAxis(const PhCameraComponent3d &camera) {
  auto *node = camera.getNode();
  if (!node)
    return PhVector3f(0.0f, 0.0f, 1.0f);
  const PhMatrix4f world = node->getWorldMatrix();
  PhVector3f forward(world(0, 2), world(1, 2), world(2, 2));
  if (forward.squaredNorm() < 1e-12f)
    return PhVector3f(0.0f, 0.0f, 1.0f);
  return forward.normalized();
}

PhLightRenderData defaultHeadlight(const PhVector3f &cameraPosition,
                                   const PhVector3f &cameraForward) {
  PhLightRenderData light;
  light.kind = PhLightKind::Directional;
  // Tilted off the view axis so curved surfaces still show a terminator; a
  // light exactly along the view flattens everything it hits.
  light.direction =
      (cameraForward + PhVector3f(0.25f, -0.4f, 0.0f)).normalized();
  light.position = cameraPosition;
  light.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  light.intensity = 2.5f;
  return light;
}

void collectLighting(PhNode3d *root, PhScene3dRenderMode mode,
                     const PhColor &ambient, const PhVector3f &cameraPosition,
                     const PhVector3f &cameraForward, PhFrameLighting &out) {
  out.ambient = ambient;
  out.lights.clear();

  std::vector<PhLightSource3d *> sources;
  collectLightSources(root, mode, sources);
  for (auto *source : sources) {
    if (out.lights.size() >= PhFrameLighting::MaxLights)
      break;
    PhLightRenderData data;
    if (source->getLightData(data))
      out.lights.push_back(data);
  }

  if (out.lights.empty())
    out.lights.push_back(defaultHeadlight(cameraPosition, cameraForward));
}

// Attach the maps prepareLightMaps rendered to the sources they belong to. Both
// walk the one list of light sources in the same order, so the index is the
// link -- a source's place among the frame's lights is what identifies it.
void applyLightMaps(const std::vector<ShadowAssignment> &shadows,
                    const std::vector<CookieAssignment> &cookies,
                    PhFrameLighting &lighting) {
  for (const auto &assignment : shadows) {
    if (assignment.lightIndex >= lighting.lights.size())
      continue;
    PhLightRenderData &light = lighting.lights[assignment.lightIndex];
    light.castsShadows = true;
    light.shadowViewProjection = assignment.viewProjection;
    light.shadowTile =
        PhVector3f(assignment.tileU, assignment.tileV, assignment.tileExtent);
  }
  for (const auto &assignment : cookies) {
    if (assignment.lightIndex >= lighting.lights.size())
      continue;
    PhLightRenderData &light = lighting.lights[assignment.lightIndex];
    light.hasCookie = true;
    light.cookieTile = assignment.tile;
  }
}

// The scene's environment, or null. First one in document order wins: an
// environment is the whole surroundings, so a second would have to mean
// something the renderer has no way to express.
PhEnvironmentComponent3d *findEnvironment(PhNode3d *node,
                                          PhScene3dRenderMode mode) {
  if (!node || !node->isActiveInHierarchy())
    return nullptr;
  if (mode == PhScene3dRenderMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return nullptr;

  for (auto *environment : node->getComponents<PhEnvironmentComponent3d>()) {
    if (!environment || !environment->isEnabled())
      continue;
    if (mode == PhScene3dRenderMode::Runtime &&
        environment->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    return environment;
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    if (auto *found = findEnvironment(node->getChild(i), mode))
      return found;
  return nullptr;
}

void collectProjectorComponents(PhNode3d *node, PhScene3dRenderMode mode,
                                std::vector<PhProjectorComponent3d *> &out) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (mode == PhScene3dRenderMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (auto *projector : node->getComponents<PhProjectorComponent3d>()) {
    if (!projector || !projector->isEnabled())
      continue;
    if (mode == PhScene3dRenderMode::Runtime &&
        projector->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    out.push_back(projector);
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectProjectorComponents(node->getChild(i), mode, out);
}

} // namespace

PhScene3d::PhScene3d()
    : PhScene(SceneType::Scene3D), _impl(std::make_unique<Impl>()) {
  _impl->rootNode = std::make_unique<PhNode3d>("Root");
  _impl->rootNode->setScene(this);
}

PhScene3d::~PhScene3d() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhScene3d::setRuntimeCamera(PhCameraComponent3d *camera) {
  if (camera) {
    auto *node = camera->getNode();
    if (!node || node->getScene() != this ||
        node->hasFlag(PhNodeFlag::EditorOnly) ||
        camera->hasFlag(PhComponentFlag::EditorOnly)) {
      return;
    }
  }
  _impl->runtimeCamera = camera;
}
PhCameraComponent3d *PhScene3d::getRuntimeCamera() {
  return _impl->runtimeCamera;
}
const PhCameraComponent3d *PhScene3d::getRuntimeCamera() const {
  return _impl->runtimeCamera;
}

std::vector<PhLightComponent3d *> PhScene3d::getLights() const {
  std::vector<PhLightSource3d *> sources;
  collectLightSources(_impl->rootNode.get(), PhScene3dRenderMode::Runtime,
                      sources);
  // Lamps only: this is the scene's light list, and a projector is reported by
  // whatever asks about projectors.
  std::vector<PhLightComponent3d *> lights;
  for (auto *source : sources)
    if (auto *light = dynamic_cast<PhLightComponent3d *>(source))
      lights.push_back(light);
  return lights;
}

void PhScene3d::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}
PhColor PhScene3d::getClearColor() const { return _impl->clearColor; }
void PhScene3d::setAmbientLight(const PhColor &color) {
  _impl->ambientLight = color;
}
PhColor PhScene3d::getAmbientLight() const { return _impl->ambientLight; }

std::vector<PhPhysicsWorldComponent3d *> PhScene3d::getPhysicsWorlds() const {
  std::vector<PhPhysicsWorldComponent3d *> worlds;
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || node->hasFlag(PhNodeFlag::EditorOnly))
      return;
    for (auto *world : node->getComponents<PhPhysicsWorldComponent3d>())
      if (world && world->isEnabled())
        worlds.push_back(world);
    for (auto *child : node->getChildren())
      walk(child);
  };
  walk(_impl->rootNode.get());
  return worlds;
}

PhNode3d *PhScene3d::getRootNode() { return _impl->rootNode.get(); }
const PhNode3d *PhScene3d::getRootNode() const { return _impl->rootNode.get(); }

PhNode3d *PhScene3d::createNode(const std::string &name) {
  return _impl->rootNode ? _impl->rootNode->createChild(name) : nullptr;
}

PhNode3d *
PhScene3d::createNodeWithComponent(const std::string &componentTypeName,
                                   const std::string &name) {
  return createNodeWithComponentProperties(componentTypeName, {}, name);
}

PhNode3d *PhScene3d::createNodeWithComponentProperties(
    const std::string &componentTypeName,
    const std::map<std::string, PhVariant> &properties,
    const std::string &name) {
  auto description = describeComponentType(componentTypeName);
  if (description.empty())
    return nullptr;

  std::string nodeName = name;
  if (nodeName.empty())
    nodeName = description["displayName"].toString();
  if (nodeName.empty())
    nodeName = componentTypeName;

  auto *node = createNode(nodeName);
  if (!node)
    return nullptr;
  if (!node->createComponentWithProperties(componentTypeName, properties)) {
    removeNodeSafe(node);
    return nullptr;
  }
  return node;
}

std::vector<std::string> PhScene3d::getComponentTypeNames() const {
  return componentTypeNamesForBase("Component3d");
}

std::vector<PhVariant> PhScene3d::getComponentTypeCatalog() const {
  return componentTypeCatalogForBase("Component3d");
}

std::map<std::string, PhVariant>
PhScene3d::describeComponentType(const std::string &typeName) const {
  return describeComponentTypeForBase("Component3d", typeName);
}

void PhScene3d::onSceneLoad() {
  if (_impl->rootNode)
    _impl->rootNode->load();
}
void PhScene3d::onSceneUnload() {
  if (_impl->rootNode)
    _impl->rootNode->unload();
}
void PhScene3d::onSceneStart() {
  if (_impl->rootNode)
    _impl->rootNode->start();
}
void PhScene3d::onSceneStop() {
  if (_impl->rootNode)
    _impl->rootNode->stop();
  _impl->overlayRenderer.invalidate();
}
void PhScene3d::onSceneUpdate(double deltaTime) {
  if (_impl->rootNode)
    _impl->rootNode->update(deltaTime);
}

bool PhScene3d::dispatchEvent(const PhEvent &event) {
  // Phase 1: priority handlers (e.g. gizmo) — order-independent from tree
  for (auto *h : _impl->priorityHandlers) {
    if (h && h->isEnabled() && h->onEvent(event))
      return true;
  }
  // Phase 2: normal tree traversal
  if (_impl->rootNode)
    return _impl->rootNode->onEvent(event);
  return false;
}

void PhScene3d::addPriorityEventHandler(PhComponent3d *handler) {
  if (!handler)
    return;
  auto &v = _impl->priorityHandlers;
  if (std::find(v.begin(), v.end(), handler) == v.end())
    v.push_back(handler);
}

void PhScene3d::removePriorityEventHandler(PhComponent3d *handler) {
  auto &v = _impl->priorityHandlers;
  v.erase(std::remove(v.begin(), v.end(), handler), v.end());
}

void PhScene3d::onSceneEvent(const PhEvent &event) { dispatchEvent(event); }

void PhScene3d::renderScene(PhGpuCommandBuffer &commandBuffer) {
  if (_impl->runtimeCamera)
    renderScene(commandBuffer, *_impl->runtimeCamera,
                PhScene3dRenderMode::Runtime);
}

void PhScene3d::onSceneRender(PhGpuCommandBuffer &commandBuffer) {
  renderScene(commandBuffer);
}

// One viewpoint's depth map: where it looks from and which tile it landed in.
struct PhScene3d::DepthMapRequest {
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  uint32_t tile = 0;
};

// One source's image, and the cookie-atlas tile it is copied into.
struct PhScene3d::CookieBlit {
  PhGpuTexture *source = nullptr;
  uint32_t tile = 0;
};

namespace {

void expandBounds(const PhNode3d *node, PhAABB &out) {
  if (!node || !node->isActiveInHierarchy())
    return;

  for (auto *mesh : node->getComponents<PhMeshComponent3d>()) {
    if (!mesh || !mesh->isEnabled())
      continue;
    auto resource = mesh->getMesh();
    auto *data = resource.get();
    if (!data)
      continue;
    const PhAABB &local = data->getLocalBounds();
    if (!local.isValid())
      continue;

    // All eight corners: a rotated box's world extent is not its transformed
    // min and max.
    const PhMatrix4f world = node->getWorldMatrix();
    for (int corner = 0; corner < 8; ++corner) {
      const PhVector3f p((corner & 1) ? local.max.x() : local.min.x(),
                         (corner & 2) ? local.max.y() : local.min.y(),
                         (corner & 4) ? local.max.z() : local.min.z());
      const auto w = world * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
      out.expand(PhVector3f(w(0), w(1), w(2)));
    }
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    expandBounds(node->getChild(i), out);
}

} // namespace

namespace {} // namespace

PhAABB PhScene3d::computeWorldBounds() const {
  PhAABB bounds;
  expandBounds(_impl->rootNode.get(), bounds);
  return bounds;
}

void PhScene3d::prepareLightMaps(PhGpuCommandBuffer &commandBuffer,
                                 PhScene3dRenderMode mode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  _impl->frameShadows.clear();
  _impl->frameCookies.clear();
  _impl->frameProjectorTiles.clear();
  _impl->framePanoramicTiles.clear();

  // One traversal for every source that lights the scene. A lamp and a
  // projector want the same two things -- a depth map of the scene from where
  // they stand, and somewhere to put the image they project -- so they are
  // collected together and served together.
  std::vector<PhLightSource3d *> sources;
  collectLightSources(getRootNode(), mode, sources);

  std::vector<DepthMapRequest> requests;
  std::vector<CookieBlit> blits;
  requests.reserve(sources.size());

  const PhAABB bounds = computeWorldBounds();

  // Sized by the number of maps, not the number of sources: a point light
  // shines everywhere and so needs six of them.
  uint32_t depthMaps = 0;
  for (auto *source : sources)
    if (source->wantsDepthMap())
      depthMaps += std::max(source->depthMapCount(), 1u);

  if (!_impl->shadowAtlas.beginFrame(depthMaps)) {
    _impl->depthMapsValid = false;
    return;
  }
  // Sized before anything is allocated, so a source's tile is stable for the
  // whole frame. Always created, even with no cookies at all: the surface
  // shaders declare the sampler unconditionally.
  size_t cookieCount = 0;
  for (auto *source : sources)
    if (source->getCookieTexture())
      ++cookieCount;
  const bool cookiesReady =
      _impl->cookieAtlas.beginFrame(static_cast<uint32_t>(cookieCount));

  // Assignments are recomputed every call and only the rasterization is
  // cached, so the tiles a view reads are always this call's, whether or not
  // anything was drawn into them.
  size_t lightIndex = 0;
  for (auto *source : sources) {
    PhLightRenderData data;
    const bool lights =
        lightIndex < PhFrameLighting::MaxLights && source->getLightData(data);
    const size_t index = lights ? lightIndex++ : 0;

    if (source->wantsDepthMap()) {
      // A point light needs six maps, everything else one. They are allocated
      // back to back, so the shading finds face k by advancing k tiles from the
      // first -- no need to carry six rectangles per light.
      const uint32_t maps = std::max(source->depthMapCount(), 1u);
      uint32_t firstTile = 0;
      PhMatrix4f firstMatrix = PhMatrix4f::Identity();
      bool allocated = false;
      for (uint32_t face = 0; face < maps; ++face) {
        PhMatrix4f viewProjection;
        if (!source->getDepthMapMatrix(bounds, face, viewProjection))
          break;
        uint32_t tile = 0;
        if (!_impl->shadowAtlas.allocateTile(tile))
          break;
        if (face == 0) {
          firstTile = tile;
          firstMatrix = viewProjection;
          allocated = true;
        }
        requests.push_back({viewProjection, tile});
      }

      if (allocated) {
        if (lights) {
          ShadowAssignment assignment;
          assignment.lightIndex = index;
          // How the shading looks a surface up, for a source with one map. A
          // point light has six and derives each from its own position, so it
          // reads only the rectangle.
          assignment.viewProjection = firstMatrix;
          _impl->shadowAtlas.tileUvRect(firstTile, assignment.tileU,
                                        assignment.tileV,
                                        assignment.tileExtent);
          _impl->frameShadows.push_back(assignment);
        } else if (auto *panoramic =
                       dynamic_cast<PhPanoramicProjectorComponent3d *>(
                           source)) {
          PhVector3f rect;
          _impl->shadowAtlas.tileUvRect(firstTile, rect.x(), rect.y(),
                                        rect.z());
          _impl->framePanoramicTiles[panoramic] = rect;
        } else if (auto *projector =
                       dynamic_cast<PhProjectorComponent3d *>(source)) {
          // A projector shading as a decal draws in a pass of its own and so
          // reads its tile from there rather than from the frame's lighting.
          PhVector3f rect;
          _impl->shadowAtlas.tileUvRect(firstTile, rect.x(), rect.y(),
                                        rect.z());
          _impl->frameProjectorTiles[projector] = rect;
        }
      }
    }

    if (!lights || !cookiesReady)
      continue;
    auto *cookie = source->getCookieTexture();
    uint32_t cookieTile = 0;
    if (cookie && _impl->cookieAtlas.allocateTile(cookieTile)) {
      CookieAssignment assignment;
      assignment.lightIndex = index;
      _impl->cookieAtlas.tileUvRect(cookieTile, assignment.tile.x(),
                                    assignment.tile.y(), assignment.tile.z());
      _impl->frameCookies.push_back(assignment);
      blits.push_back({cookie, cookieTile});
    }
  }

  // The images go in every frame: a projector can be showing a video or a live
  // camera, and there is no cheap way to ask a texture whether its pixels
  // changed. A blit of a handful of tiles is not worth a cache that could be
  // wrong.
  bool firstBlit = true;
  for (const auto &blit : blits) {
    int x = 0;
    int y = 0;
    int tileSize = 0;
    _impl->cookieAtlas.tileViewport(blit.tile, x, y, tileSize);
    commandBuffer.blitTexture(*blit.source, *_impl->cookieAtlas.texture(), x, y,
                              tileSize, tileSize, PhColor::Transparent, 0, 0, 0,
                              0, firstBlit);
    firstBlit = false;
  }

  if (requests.empty()) {
    _impl->depthMapsValid = false;
    return;
  }

  // A map is a function of the geometry in front of the viewpoint and of the
  // viewpoint's own matrix, and of nothing else: not the viewing camera, not
  // time. Hash all of them together with the atlas's shape -- growing it builds
  // a new texture and loses everything in it.
  //
  // One signature for the whole atlas rather than one per tile, because a tile
  // can only be re-rendered by clearing, and a clear covers the whole
  // attachment. Partial invalidation is not expressible; all or nothing is.
  uint64_t signature = depthGeometrySignature(mode);
  PhHash::combine(signature, _impl->shadowAtlas.tileCapacity());
  for (const auto &request : requests) {
    PhHash::combineFloats(signature, request.viewProjection.data(), 16);
    PhHash::combine(signature, request.tile);
  }

  if (_impl->depthMapsValid && signature == _impl->depthMapSignature)
    return;

  const PhRender3dMode depthMode = mode == PhScene3dRenderMode::Editor
                                       ? PhRender3dMode::Editor
                                       : PhRender3dMode::Runtime;

  bool first = true;
  for (const auto &request : requests) {
    int x = 0;
    int y = 0;
    int tileSize = 0;
    _impl->shadowAtlas.tileViewport(request.tile, x, y, tileSize);

    PhGpuColorTargetInfo colorInfo;
    colorInfo.texture = _impl->shadowAtlas.colorTexture();
    colorInfo.clear = first;
    colorInfo.store = false;

    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = _impl->shadowAtlas.depthTexture();
    depthInfo.clearDepth = 1.0f;
    // Only the first pass clears: the others would wipe the maps already in
    // the atlas, since a clear covers the whole attachment and not the
    // viewport.
    depthInfo.clearDepthEnabled = first;
    depthInfo.storeDepth = true;
    first = false;

    if (!commandBuffer.beginRenderPass(&colorInfo, 1, &depthInfo))
      continue;

    PhGpuViewport viewport;
    viewport.x = static_cast<float>(x);
    viewport.y = static_cast<float>(y);
    viewport.w = static_cast<float>(tileSize);
    viewport.h = static_cast<float>(tileSize);
    commandBuffer.setViewport(viewport);

    PhGpuScissor scissor;
    scissor.x = x;
    scissor.y = y;
    scissor.w = tileSize;
    scissor.h = tileSize;
    commandBuffer.setScissor(scissor);

    PhDepthRender3dContext ctx{commandBuffer, request.viewProjection,
                               depthMode};
    renderDepthNode(getRootNode(), ctx);
    commandBuffer.endRenderPass();
  }

  _impl->depthMapSignature = signature;
  _impl->depthMapsValid = true;
}

const PhEnvironmentRenderData *PhScene3d::getFrameEnvironment() const {
  return _impl->hasFrameEnvironment ? &_impl->frameEnvironment : nullptr;
}

void PhScene3d::prepareEnvironment(PhGpuCommandBuffer &commandBuffer,
                                   PhScene3dRenderMode mode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  _impl->hasFrameEnvironment = false;
  _impl->frameEnvironment = PhEnvironmentRenderData{};

  auto *environment = findEnvironment(getRootNode(), mode);
  if (!environment)
    return;

  PhEnvironmentRenderData data;
  if (!environment->getRenderData(data))
    return;

  // A live source -- a camera, a video, a webcam -- is a different image every
  // frame, so its convolutions have to be redone. A still one is convolved
  // once and then costs nothing.
  // A source that produces its pixels on the GPU -- a camera's render target --
  // rewrites the same texture with no version bump and no upload to notice, so
  // the only honest answer is to redo the convolution every frame it could have
  // changed. Everything else is caught by the content version.
  auto texture = environment->getTexture();
  if (texture && texture->isLive())
    environment->map().markDirty();

  if (texture)
    environment->map().update(*texture.get(), data.layout);

  // Re-read: update() is what makes the maps valid.
  if (!environment->getRenderData(data))
    return;
  _impl->frameEnvironment = data;
  _impl->hasFrameEnvironment = true;
}

void PhScene3d::renderScene(PhGpuCommandBuffer &commandBuffer,
                            PhCameraComponent3d &camera,
                            PhScene3dRenderMode mode, uint32_t viewportWidth,
                            uint32_t viewportHeight,
                            PhShadingMode shadingMode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  PhMatrix4f viewInv = camera.getViewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));
  renderSceneViewLocked(commandBuffer, camera.getViewProjectionMatrix(),
                        cameraPos, cameraForwardAxis(camera), mode,
                        viewportWidth, viewportHeight, shadingMode);
}

// The body of a scene pass, given where it is seen from rather than by whom.
// A panoramic camera has no view-projection of its own -- it has six -- so what
// it drives is this.
void PhScene3d::renderSceneViewLocked(
    PhGpuCommandBuffer &commandBuffer, const PhMatrix4f &viewProjection,
    const PhVector3f &cameraPos, const PhVector3f &cameraForward,
    PhScene3dRenderMode mode, uint32_t viewportWidth, uint32_t viewportHeight,
    PhShadingMode shadingMode) {
  std::vector<PhProjectorRenderData> projectors;
  collectProjectors(getRootNode(), mode, _impl->frameProjectorTiles,
                    _impl->framePanoramicTiles,
                    static_cast<float>(_impl->shadowAtlas.tilesPerSide()),
                    projectors);
  PhFrameLighting lighting;
  collectLighting(getRootNode(), mode, _impl->ambientLight, cameraPos,
                  cameraForward, lighting);
  applyLightMaps(_impl->frameShadows, _impl->frameCookies, lighting);
  // Bound whenever the atlas holds anything, not only when a light casts: the
  // projectors read their occlusion out of the same texture.
  if (_impl->shadowAtlas.isValid() && _impl->depthMapsValid) {
    lighting.shadowAtlas = _impl->shadowAtlas.depthTexture();
    lighting.shadowSampler = _impl->shadowAtlas.sampler();
    lighting.shadowTexelSize =
        _impl->shadowAtlas.size() > 0
            ? 1.0f / static_cast<float>(_impl->shadowAtlas.size())
            : 0.0f;
    lighting.shadowTilesPerSide = _impl->shadowAtlas.tilesPerSide();
  }
  if (_impl->cookieAtlas.isValid()) {
    lighting.cookieAtlas = _impl->cookieAtlas.texture();
    lighting.cookieSampler = _impl->cookieAtlas.sampler();
  }
  if (_impl->hasFrameEnvironment)
    lighting.environment = &_impl->frameEnvironment;

  // The backdrop goes down first, with depth off, so the geometry covers it.
  if (_impl->hasFrameEnvironment && _impl->frameEnvironment.showBackground)
    _impl->skyboxRenderer.render(commandBuffer, _impl->frameEnvironment,
                                 viewProjection, cameraPos);

  PhMeshRenderBatch3d meshBatch;
  PhRender3dContext context{commandBuffer,
                            viewProjection,
                            cameraPos,
                            mode == PhScene3dRenderMode::Editor
                                ? PhRender3dMode::Editor
                                : PhRender3dMode::Runtime,
                            static_cast<float>(viewportWidth),
                            static_cast<float>(viewportHeight),
                            &projectors,
                            &lighting,
                            shadingMode,
                            PhRender3dPass::Opaque,
                            &meshBatch};
  renderNode(getRootNode(), context);
  meshBatch.flush(context);

  context.pass = PhRender3dPass::Transparent;
  context.meshBatch = nullptr;
  renderNode(getRootNode(), context);
}

void PhScene3d::renderOverlay(PhGpuCommandBuffer &commandBuffer,
                              PhCameraComponent3d &camera,
                              PhScene3dRenderMode mode, uint32_t viewportWidth,
                              uint32_t viewportHeight,
                              const PhNode3d *selectedNode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  PhMatrix4f viewProjection = camera.getViewProjectionMatrix();
  PhMatrix4f viewInv = camera.getViewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));

  PhRender3dContext context{commandBuffer,
                            viewProjection,
                            cameraPos,
                            mode == PhScene3dRenderMode::Editor
                                ? PhRender3dMode::Editor
                                : PhRender3dMode::Runtime,
                            static_cast<float>(viewportWidth),
                            static_cast<float>(viewportHeight),
                            nullptr,
                            nullptr,
                            PhShadingMode::Full,
                            PhRender3dPass::Overlay,
                            nullptr};
  renderNode(getRootNode(), context);

  if (mode == PhScene3dRenderMode::Editor)
    renderEditorItems(commandBuffer, camera, viewProjection, cameraPos,
                      viewportWidth, viewportHeight, selectedNode);
}

void PhScene3d::renderEditorItems(PhGpuCommandBuffer &commandBuffer,
                                  PhCameraComponent3d &camera,
                                  const PhMatrix4f &viewProjection,
                                  const PhVector3f &cameraPosition,
                                  uint32_t viewportWidth,
                                  uint32_t viewportHeight,
                                  const PhNode3d *selectedNode) {
  if (_impl->rootNode) {
    auto *gizmo =
        _impl->rootNode->getComponentInChildren<PhTransformGizmoComponent3d>();
    if (gizmo)
      gizmo->render(commandBuffer, viewProjection, cameraPosition,
                    static_cast<float>(viewportWidth),
                    static_cast<float>(viewportHeight));
  }

  _impl->overlayRenderer.render(commandBuffer, viewProjection, cameraPosition,
                                static_cast<float>(viewportWidth),
                                static_cast<float>(viewportHeight),
                                getRootNode(), &camera, selectedNode);
}

void PhScene3d::collectTargetCameras(PhNode3d *node,
                                     std::vector<PhCameraComponent3d *> &out) {
  if (!node || !node->isActiveInHierarchy() ||
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;
  for (auto *cam : node->getComponents<PhCameraComponent3d>())
    if (cam && cam->isEnabled() && !cam->hasFlag(PhComponentFlag::EditorOnly) &&
        cam->getTargetTexture())
      out.push_back(cam);
  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectTargetCameras(node->getChild(i), out);
}

namespace {

void collectPanoramicCameras(PhNode3d *node,
                             std::vector<PhPanoramicCameraComponent3d *> &out) {
  if (!node || !node->isActiveInHierarchy())
    return;
  for (auto *camera : node->getComponents<PhPanoramicCameraComponent3d>())
    if (camera && camera->isEnabled() && camera->getTargetTexture().get())
      out.push_back(camera);
  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectPanoramicCameras(node->getChild(i), out);
}

} // namespace

void PhScene3d::renderPanoramicCameras(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  std::vector<PhPanoramicCameraComponent3d *> cameras;
  collectPanoramicCameras(getRootNode(), cameras);

  for (auto *camera : cameras) {
    auto *rt = camera->getTargetTexture().get();
    auto *node = camera->getNode();
    if (!rt || !node)
      continue;
    PhGpuTexture *scene = rt->getSceneTarget();
    if (!scene || !scene->isValid())
      continue;
    if (!_impl->panorama.ensureCreated(camera->getFaceSize()))
      continue;

    const PhMatrix4f world = node->getWorldMatrix();
    const PhVector3f position(world(0, 3), world(1, 3), world(2, 3));

    // Six square views from the one place. Each is an ordinary scene pass, so
    // everything a scene has -- lighting, shadows, projectors, the environment
    // -- is in the panorama without any of it knowing this is one.
    for (uint32_t face = 0; face < PhCubeFace::Count; ++face) {
      int x = 0;
      int y = 0;
      int size = 0;
      _impl->panorama.faceViewport(face, x, y, size);

      PhGpuColorTargetInfo colorInfo;
      colorInfo.texture = _impl->panorama.faceTexture();
      const PhColor authored = camera->getBackgroundColor();
      colorInfo.clearColor =
          PhColor(std::pow(authored.r, 2.2f), std::pow(authored.g, 2.2f),
                  std::pow(authored.b, 2.2f), authored.a);
      // Only the first face clears: a clear covers the whole attachment, so a
      // later one would wipe the faces already drawn.
      colorInfo.clear = face == 0;
      colorInfo.store = true;

      PhGpuDepthStencilTargetInfo depthInfo;
      depthInfo.texture = _impl->panorama.faceDepth();
      depthInfo.clearDepth = 1.0f;
      depthInfo.clearDepthEnabled = face == 0;
      depthInfo.storeDepth = true;

      if (!commandBuffer.beginRenderPass(&colorInfo, 1, &depthInfo))
        continue;

      PhGpuViewport viewport;
      viewport.x = static_cast<float>(x);
      viewport.y = static_cast<float>(y);
      viewport.w = static_cast<float>(size);
      viewport.h = static_cast<float>(size);
      commandBuffer.setViewport(viewport);

      PhGpuScissor scissor;
      scissor.x = x;
      scissor.y = y;
      scissor.w = size;
      scissor.h = size;
      commandBuffer.setScissor(scissor);

      PhVector3f tangent;
      PhVector3f bitangent;
      PhVector3f normal;
      PhCubeFace::basis(face, tangent, bitangent, normal);
      const PhMatrix4f viewProjection = PhCubeFace::viewProjection(
          face, position, camera->getNearPlane(), camera->getFarPlane());

      renderSceneViewLocked(commandBuffer, viewProjection, position, normal,
                            PhScene3dRenderMode::Runtime,
                            static_cast<uint32_t>(size),
                            static_cast<uint32_t>(size), PhShadingMode::Full);
      commandBuffer.endRenderPass();
    }

    _impl->panorama.composite(commandBuffer, *scene, camera->getLayout(),
                              camera->getBackgroundColor());
    rt->postProcess(commandBuffer);
  }
}

void PhScene3d::renderTargetTextures(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  std::vector<PhCameraComponent3d *> cameras;
  collectTargetCameras(getRootNode(), cameras);

  for (auto *cam : cameras) {
    auto texRef = cam->getTargetTexture();
    auto *rt = texRef.get();
    if (!rt)
      continue;

    PhGpuTexture *color = rt->getColorTarget();
    PhGpuTexture *scene = rt->getSceneTarget();
    PhGpuTexture *depth = rt->getDepthTarget();
    if (!color || !color->isValid() || !scene || !scene->isValid() || !depth ||
        !depth->isValid())
      continue;

    if (rt->getHeight() > 0)
      cam->setAspectRatio(static_cast<float>(rt->getWidth()) /
                          static_cast<float>(rt->getHeight()));

    PhGpuColorTargetInfo colorInfo;
    colorInfo.texture = scene;
    // Display-space colour into a linear target; see PhScene3dRenderer.
    const PhColor authoredClear = rt->getClearColor();
    colorInfo.clearColor = PhColor(
        std::pow(authoredClear.r, 2.2f), std::pow(authoredClear.g, 2.2f),
        std::pow(authoredClear.b, 2.2f), authoredClear.a);
    colorInfo.clear = true;
    colorInfo.store = true;

    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = depth;
    depthInfo.clearDepth = 1.0f;
    depthInfo.clearDepthEnabled = true;
    // Kept for the overlay pass, which draws after tone mapping and still has
    // to be occluded by the geometry in front of it.
    depthInfo.storeDepth = true;

    if (!commandBuffer.beginRenderPass(&colorInfo, 1, &depthInfo))
      continue;
    PhMatrix4f viewProjection = cam->getViewProjectionMatrix();
    PhMatrix4f viewInv = cam->getViewMatrix().inverse();
    PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));
    std::vector<PhProjectorRenderData> projectors;
    collectProjectors(getRootNode(), PhScene3dRenderMode::Runtime,
                      _impl->frameProjectorTiles, _impl->framePanoramicTiles,
                      static_cast<float>(_impl->shadowAtlas.tilesPerSide()),
                      projectors);
    PhFrameLighting lighting;
    collectLighting(getRootNode(), PhScene3dRenderMode::Runtime,
                    _impl->ambientLight, cameraPos, cameraForwardAxis(*cam),
                    lighting);
    // The same atlas the viewport reads. A camera rendering to a texture is
    // still looking at this scene, so it is lit and occluded by the same maps.
    applyLightMaps(_impl->frameShadows, _impl->frameCookies, lighting);
    if (_impl->shadowAtlas.isValid() && _impl->depthMapsValid) {
      lighting.shadowAtlas = _impl->shadowAtlas.depthTexture();
      lighting.shadowSampler = _impl->shadowAtlas.sampler();
      lighting.shadowTexelSize =
          _impl->shadowAtlas.size() > 0
              ? 1.0f / static_cast<float>(_impl->shadowAtlas.size())
              : 0.0f;
      lighting.shadowTilesPerSide = _impl->shadowAtlas.tilesPerSide();
    }
    if (_impl->cookieAtlas.isValid()) {
      lighting.cookieAtlas = _impl->cookieAtlas.texture();
      lighting.cookieSampler = _impl->cookieAtlas.sampler();
    }
    if (_impl->hasFrameEnvironment)
      lighting.environment = &_impl->frameEnvironment;

    if (_impl->hasFrameEnvironment && _impl->frameEnvironment.showBackground)
      _impl->skyboxRenderer.render(commandBuffer, _impl->frameEnvironment,
                                   viewProjection, cameraPos);

    PhMeshRenderBatch3d meshBatch;
    PhRender3dContext context{commandBuffer,
                              viewProjection,
                              cameraPos,
                              PhRender3dMode::Runtime,
                              static_cast<float>(rt->getWidth()),
                              static_cast<float>(rt->getHeight()),
                              &projectors,
                              &lighting,
                              PhShadingMode::Full,
                              PhRender3dPass::Opaque,
                              &meshBatch};
    renderNode(getRootNode(), context);
    meshBatch.flush(context);

    context.pass = PhRender3dPass::Transparent;
    context.meshBatch = nullptr;
    renderNode(getRootNode(), context);
    commandBuffer.endRenderPass();

    // Exposure / tone mapping / FXAA from the HDR scene target into the colour
    // target other materials sample.
    rt->postProcess(commandBuffer);

    // Overlay-pass components draw onto the finished image, against the depth
    // the scene left behind.
    PhGpuColorTargetInfo overlayColor;
    overlayColor.texture = color;
    overlayColor.clear = false;
    overlayColor.store = true;

    PhGpuDepthStencilTargetInfo overlayDepth;
    overlayDepth.texture = depth;
    overlayDepth.clearDepthEnabled = false;
    overlayDepth.storeDepth = false;

    if (commandBuffer.beginRenderPass(&overlayColor, 1, &overlayDepth)) {
      context.pass = PhRender3dPass::Overlay;
      context.projectors = nullptr;
      renderNode(getRootNode(), context);
      commandBuffer.endRenderPass();
    }
  }
}

namespace {

bool nodeHasLiveContent(const PhNode3d *node) {
  if (!node || !node->isActiveInHierarchy())
    return false;
  for (auto *component : node->getAllComponents())
    if (component && component->isEnabled() && component->hasLiveContent())
      return true;
  for (size_t i = 0; i < node->getChildCount(); ++i)
    if (nodeHasLiveContent(node->getChild(i)))
      return true;
  return false;
}

} // namespace

bool PhScene3d::hasLiveContent() const {
  return nodeHasLiveContent(getRootNode());
}

void PhScene3d::renderNode(PhNode3d *node, const PhRender3dContext &context) {
  if (!node || !node->isActiveInHierarchy())
    return;
  const bool editor = context.mode == PhRender3dMode::Editor;
  if (!editor && node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (auto *c : node->getAllComponents())
    if (c && c->isEnabled() &&
        (editor || !c->hasFlag(PhComponentFlag::EditorOnly)) &&
        c->drawsInPass(context.pass))
      c->render3d(context);

  for (size_t i = 0; i < node->getChildCount(); ++i)
    renderNode(node->getChild(i), context);
}

namespace {

// Mirrors renderDepthNode's filtering: the signature must cover exactly the
// nodes and components that pass would draw, no more and no less.
void accumulateDepthSignature(const PhNode3d *node, PhScene3dRenderMode mode,
                              uint64_t &seed) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (mode == PhScene3dRenderMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (const auto *c : node->getAllComponents()) {
    if (!c || !c->isEnabled())
      continue;
    if (mode == PhScene3dRenderMode::Runtime &&
        c->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    const uint64_t contribution = c->depthSignature();
    if (contribution != 0)
      PhHash::combine(seed, contribution);
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    accumulateDepthSignature(node->getChild(i), mode, seed);
}

} // namespace

uint64_t PhScene3d::depthGeometrySignature(PhScene3dRenderMode mode) const {
  uint64_t seed = 0;
  accumulateDepthSignature(getRootNode(), mode, seed);
  return seed;
}

void PhScene3d::renderDepthNode(PhNode3d *node,
                                const PhDepthRender3dContext &context) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (context.mode == PhRender3dMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (auto *c : node->getAllComponents())
    if (c && c->isEnabled() &&
        (context.mode == PhRender3dMode::Editor ||
         !c->hasFlag(PhComponentFlag::EditorOnly)))
      c->renderDepth3d(context);

  for (size_t i = 0; i < node->getChildCount(); ++i)
    renderDepthNode(node->getChild(i), context);
}

PhNode3d *PhScene3d::pickNode(float screenX, float screenY,
                              const PhCameraComponent3d &camera,
                              uint32_t viewportWidth, uint32_t viewportHeight,
                              uint32_t excludeFlags) {
  const float w = static_cast<float>(viewportWidth);
  const float h = static_cast<float>(viewportHeight);
  if (w <= 0.0f || h <= 0.0f)
    return nullptr;

  // Screen pixel -> world ray (same unprojection the gizmo uses).
  const float ndcX = 2.0f * screenX / w - 1.0f;
  const float ndcY = 1.0f - 2.0f * screenY / h;
  const PhMatrix4f invVP = camera.getViewProjectionMatrix().inverse();
  auto unproject = [&](float z) -> PhVector3f {
    auto hv = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    const float iw = hv(3);
    return PhVector3f(hv(0) / iw, hv(1) / iw, hv(2) / iw);
  };
  PhPickContext ctx;
  ctx.cursor = {screenX, screenY};
  ctx.rayOrigin = unproject(0.0f);
  ctx.rayDirection = (unproject(1.0f) - ctx.rayOrigin).normalized();
  ctx.viewProjection = camera.getViewProjectionMatrix();
  ctx.viewportWidth = w;
  ctx.viewportHeight = h;

  // Type-agnostic traversal: each component reports its own hit distance via
  // PhComponent3d::pick. The nearest world-space hit wins, so a component
  // behind another (e.g. a camera gizmo behind a model) is correctly occluded.
  PhNode3d *best = nullptr;
  float bestT = std::numeric_limits<float>::max();

  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if ((node->getFlags() & excludeFlags) == 0) {
      for (auto *c : node->getAllComponents()) {
        if (!c || !c->isEnabled() || c == &camera)
          continue;
        const float t = c->pick(ctx);
        if (t >= 0.0f && t < bestT) {
          bestT = t;
          best = node;
        }
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());
  return best;
}

void PhScene3d::removeNodeSafe(PhNode3d *node) {
  if (!node || node->isDestroyPending())
    return;
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  node->destroyLater();
  if (node->isStarted())
    node->stop();
  if (node->isLoaded())
    node->unload();
  if (node->getParent())
    node->getParent()->removeChild(node);
  _impl->pendingDestroyNodes.push_back(std::unique_ptr<PhNode3d>(node));
}

void PhScene3d::flushPendingDeletions() { _impl->pendingDestroyNodes.clear(); }

std::vector<PhObject *> PhScene3d::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node)
      return;
    out.push_back(node);
    for (auto *c : node->getAllComponents())
      out.push_back(c);
    for (auto *child : node->getChildren())
      walk(child);
  };
  for (auto *child : getRootNode()->getChildren())
    walk(child);
  return out;
}

namespace {

const PhPhysicsWorldComponent3d *worldOnNode(const PhNode3d *node) {
  for (auto *world : node->getComponents<PhPhysicsWorldComponent3d>())
    if (world && world->isEnabled())
      return world;
  return nullptr;
}

} // namespace

PhPhysicsSceneSnapshot PhScene3d::buildPhysicsSnapshot() const {
  const auto worlds = getPhysicsWorlds();
  return buildPhysicsSnapshot(worlds.empty() ? nullptr : worlds.front());
}

PhPhysicsSceneSnapshot
PhScene3d::buildPhysicsSnapshot(const PhPhysicsWorldComponent3d *world) const {
  PhPhysicsSceneSnapshot snapshot;
  if (!world)
    return snapshot;

  const auto worlds = getPhysicsWorlds();
  const PhPhysicsWorldComponent3d *sceneDefault =
      worlds.empty() ? nullptr : worlds.front();

  snapshot.world.sceneId = getId();
  snapshot.world.gravity = world->getGravity();
  snapshot.world.substeps = world->getSubsteps();
  snapshot.world.deterministic = world->getDeterministic();
  snapshot.world.collisionFilterMode = world->getCollisionFilterMode();
  snapshot.world.fluidDensity = world->getFluidDensity();
  snapshot.world.fluidViscosity = world->getFluidViscosity();
  snapshot.world.fluidVelocity = world->getFluidVelocity();
  snapshot.world.settings = world->getSettings().shared();

  std::unordered_set<std::string> shapeIds;
  std::unordered_set<std::string> materialIds;

  // inheritedBody / inheritedBodyNode are the nearest rigid body at or above
  // the node. A collider carries this owner and states its transform in the
  // body's frame, so a collider on a child (e.g. a geom node under a body)
  // follows edits to its own node instead of being pinned to the body.
  std::function<void(PhNode3d *, PhRigidBodyComponent3d *, PhNode3d *,
                     const PhPhysicsWorldComponent3d *)>
      walk = [&](PhNode3d *node, PhRigidBodyComponent3d *inheritedBody,
                 PhNode3d *inheritedBodyNode,
                 const PhPhysicsWorldComponent3d *inheritedWorld) {
        // The recursive walk has already established that every ancestor is
        // active, so checking the local bit avoids walking the parent chain for
        // every node in large replicated scenes.
        if (!node || !node->isActive())
          return;
        if (node->hasFlag(PhNodeFlag::EditorOnly))
          return;
        const PhPhysicsWorldComponent3d *nodeWorld = worldOnNode(node);
        if (!nodeWorld)
          nodeWorld = inheritedWorld;
        // Another world owns this node; its own snapshot picks it up.
        // Descendants may still belong here, so the walk continues with the
        // same inherited body.
        if (nodeWorld != world) {
          for (size_t child = 0; child < node->getChildCount(); ++child)
            walk(node->getChild(child), inheritedBody, inheritedBodyNode,
                 nodeWorld);
          return;
        }

        auto *body = node->getComponent<PhRigidBodyComponent3d>();
        const bool hasBody = body && body->isEnabled() &&
                             !body->hasFlag(PhComponentFlag::EditorOnly);
        if (hasBody) {
          PhPhysicsBodyDesc desc;
          desc.bodyId = body->getId();
          desc.nodeId = node->getId();
          desc.motion = body->getMotionType();
          desc.localTransform = node->transform();
          desc.worldTransform = PhTransformf(node->getWorldMatrix());
          desc.linearVelocity = body->getLinearVelocity();
          desc.angularVelocity = body->getAngularVelocity();
          desc.mass = body->getMass();
          desc.centerOfMass = body->getCenterOfMass();
          desc.inertiaDiagonal = body->getInertiaDiagonal();
          desc.inertiaRotation = body->getInertiaRotation();
          desc.gravityScale = body->getGravityScale();
          desc.linearDamping = body->getLinearDamping();
          desc.angularDamping = body->getAngularDamping();
          desc.lockFlags = body->getLockFlags();
          desc.continuousCollision = body->getContinuousCollision();
          desc.sleepEnabled = body->getSleepEnabled();
          desc.fluidModel = body->getFluidModel();
          desc.buoyancyScale = body->getBuoyancyScale();
          desc.bluntDrag = body->getBluntDrag();
          desc.slenderDrag = body->getSlenderDrag();
          desc.angularDrag = body->getFluidAngularDrag();
          desc.kuttaLift = body->getKuttaLift();
          desc.magnusLift = body->getMagnusLift();
          desc.fluidDensity = body->getFluidDensity();
          desc.fluidViscosity = body->getFluidViscosity();
          // The ambient fluid is a world property. When the world does not name
          // a medium, lift it from the bodies that opted in (they share one,
          // e.g. air) -- this is how an imported model brings its own.
          if (desc.fluidModel != PhPhysicsFluidModel::Disabled &&
              desc.fluidDensity > 0.0f && snapshot.world.fluidDensity <= 0.0f) {
            snapshot.world.fluidDensity = desc.fluidDensity;
            snapshot.world.fluidViscosity = desc.fluidViscosity;
          }
          snapshot.bodies.push_back(std::move(desc));
        }

        auto *owningBody = hasBody ? body : inheritedBody;
        auto *owningBodyNode = hasBody ? node : inheritedBodyNode;

        for (auto *collider : node->getComponents<PhColliderComponent3d>()) {
          if (!collider || !collider->isEnabled() ||
              collider->hasFlag(PhComponentFlag::EditorOnly))
            continue;

          PhPhysicsColliderDesc desc;
          desc.colliderId = collider->getId();
          desc.nodeId = node->getId();
          // State the collider in its owning body's frame. When it sits on the
          // body node this is just its own local transform; on a descendant it
          // composes the intervening node transforms, so moving that node moves
          // the shape. Compose those from *local* transforms rather than
          // bodyWorld^-1 * colliderWorld: the latter is mathematically the same
          // but carries float noise from the body's world pose, which makes
          // this frame jitter every render-interpolated frame and spuriously
          // rebuilds a backend's compiled model (resetting the simulation).
          if (owningBody)
            desc.bodyId = owningBody->getId();
          if (owningBodyNode) {
            PhMatrix4f relative = PhMatrix4f::Identity();
            for (PhNode3d *n = node; n && n != owningBodyNode;
                 n = n->getParent())
              relative = n->transform().toMatrix() * relative;
            desc.localTransform = PhTransformf(
                relative * collider->getLocalTransform().toMatrix());
          } else {
            desc.localTransform = collider->getLocalTransform();
          }
          desc.trigger = collider->isTrigger();
          desc.contactMargin = collider->getContactMargin();
          desc.layer = collider->getLayer();
          desc.mask = collider->getMask();

          if (auto shapeRef = collider->getShape();
              auto *shape = shapeRef.get()) {
            desc.shapeId = shape->getId();
            if (shapeIds.insert(desc.shapeId).second) {
              PhCollisionShapeDesc shapeDesc;
              shapeDesc.shapeId = shape->getId();
              shapeDesc.type = shape->getShapeType();
              shapeDesc.halfExtents = shape->getHalfExtents();
              shapeDesc.radius = shape->getRadius();
              shapeDesc.height = shape->getHeight();
              if (auto mesh = shape->getMesh(); mesh.get()) {
                shapeDesc.meshId = mesh->getId();
                shapeDesc.mesh = mesh->getMesh();
              }
              snapshot.shapes.push_back(std::move(shapeDesc));
            }
          }

          if (auto materialRef = collider->getMaterial();
              auto *material = materialRef.get()) {
            desc.materialId = material->getId();
            if (materialIds.insert(desc.materialId).second) {
              PhPhysicsMaterialDesc materialDesc;
              materialDesc.materialId = material->getId();
              materialDesc.friction = material->getFriction();
              materialDesc.torsionalFriction = material->getTorsionalFriction();
              materialDesc.rollingFriction = material->getRollingFriction();
              materialDesc.restitution = material->getRestitution();
              materialDesc.density = material->getDensity();
              materialDesc.settings = material->getSettings().shared();
              snapshot.materials.push_back(std::move(materialDesc));
            }
          }

          snapshot.colliders.push_back(std::move(desc));
        }

        for (auto *joint : node->getComponents<PhJointComponent3d>()) {
          if (!joint || !joint->isEnabled() ||
              joint->hasFlag(PhComponentFlag::EditorOnly) || !body)
            continue;

          PhPhysicsJointDesc desc;
          desc.jointId = joint->getId();
          desc.bodyId = body->getId();
          if (auto connected = joint->getConnectedBody().get())
            desc.connectedBodyId = connected->getId();
          desc.type = joint->getJointType();
          desc.anchor = joint->getAnchor();
          desc.axis = joint->getAxis();
          desc.lowerLimit = joint->getLowerLimit();
          desc.upperLimit = joint->getUpperLimit();
          desc.motorEnabled = joint->isMotorEnabled();
          desc.motorTarget = joint->getMotorTarget();
          desc.motorStrength = joint->getMotorStrength();
          desc.damping = joint->getDamping();
          desc.stiffness = joint->getStiffness();
          desc.springReference = joint->getSpringReference();
          desc.armature = joint->getArmature();
          desc.frictionLoss = joint->getFrictionLoss();
          desc.initialPosition = joint->getInitialPosition();
          snapshot.joints.push_back(std::move(desc));
        }

        for (auto *actuator : node->getComponents<PhActuatorComponent3d>()) {
          if (!actuator || !actuator->isEnabled() ||
              actuator->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          // Whichever transmission the actuator is wired to; without one it
          // drives nothing and is not a constraint on the simulation.
          PhPhysicsActuatorDesc desc;
          if (auto *tendon = actuator->getTargetTendon().get()) {
            desc.target = PhPhysicsActuatorTarget::Tendon;
            desc.targetId = tendon->getId();
          } else if (auto *targetBody = actuator->getTargetBody().get()) {
            desc.target = PhPhysicsActuatorTarget::Body;
            desc.targetId = targetBody->getId();
          } else if (auto *joint = actuator->getTargetJoint().get()) {
            desc.target = PhPhysicsActuatorTarget::Joint;
            desc.targetId = joint->getId();
          } else {
            continue;
          }
          desc.actuatorId = actuator->getId();
          desc.type = actuator->getActuatorType();
          desc.gear = actuator->getGear();
          desc.gain = actuator->getGain();
          desc.damping = actuator->getDamping();
          desc.ctrlMin = actuator->getControlMin();
          desc.ctrlMax = actuator->getControlMax();
          desc.control = actuator->getControl();
          snapshot.actuators.push_back(std::move(desc));
        }

        for (auto *tendon : node->getComponents<PhTendonComponent3d>()) {
          if (!tendon || !tendon->isEnabled() ||
              tendon->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          // A fixed tendon couples joints instead of measuring a path.
          if (!tendon->getJointTerms().empty()) {
            PhPhysicsTendonDesc fixed;
            fixed.tendonId = tendon->getId();
            fixed.jointTerms = tendon->getJointTerms();
            fixed.minLength = tendon->getMinLength();
            fixed.maxLength = tendon->getMaxLength();
            snapshot.tendons.push_back(std::move(fixed));
            continue;
          }

          // A cord needs both ends; a partly-authored one is not a constraint.
          const auto &attachments = tendon->getAttachments();
          if (attachments.size() < 2)
            continue;
          bool complete = true;
          for (const auto &attachment : attachments)
            complete = complete && !attachment.bodyId.empty();
          if (!complete)
            continue;

          PhPhysicsTendonDesc desc;
          desc.tendonId = tendon->getId();
          desc.attachments = attachments;
          desc.minLength = tendon->getMinLength();
          desc.maxLength = tendon->getMaxLength();
          snapshot.tendons.push_back(std::move(desc));
        }

        for (auto *coupling :
             node->getComponents<PhJointCouplingComponent3d>()) {
          if (!coupling || !coupling->isEnabled() ||
              coupling->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          auto *jointA = coupling->getJointA().get();
          if (!jointA)
            continue; // a coupling needs at least the first joint
          PhPhysicsJointCouplingDesc desc;
          desc.couplingId = coupling->getId();
          desc.jointId1 = jointA->getId();
          if (auto *jointB = coupling->getJointB().get())
            desc.jointId2 = jointB->getId();
          desc.polycoef = coupling->getPolycoef();
          snapshot.jointCouplings.push_back(std::move(desc));
        }

        for (auto *deformable :
             node->getComponents<PhDeformableComponent3d>()) {
          if (!deformable || !deformable->isEnabled() ||
              deformable->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          auto desc = deformable->buildPhysicsDesc();
          const size_t elementSize =
              static_cast<size_t>(std::clamp(desc.dimension, 1, 3) + 1);
          if (!desc.vertices.empty() && desc.elements.size() >= elementSize &&
              desc.elements.size() % elementSize == 0)
            snapshot.deformables.push_back(std::move(desc));
        }

        for (size_t child = 0; child < node->getChildCount(); ++child)
          walk(node->getChild(child), owningBody, owningBodyNode, nodeWorld);
      };

  if (!getRootNode()->isActive())
    return snapshot;
  for (size_t child = 0; child < getRootNode()->getChildCount(); ++child)
    walk(getRootNode()->getChild(child), nullptr, nullptr, sceneDefault);
  return snapshot;
}

void PhScene3d::setBodyWorldPose(const std::string &nodeId,
                                 const PhTransformf &worldPose) {
  auto *node = dynamic_cast<PhNode3d *>(findObjectById(nodeId));
  if (!node)
    return;
  // Set position/rotation in place; never assign a whole PhTransform (that
  // copies a null parent and severs the node's parent link, which breaks
  // nested bodies e.g. an imported model under a converted root).
  PhMatrix4f localMatrix = worldPose.toMatrix();
  if (auto *parent = node->getParent())
    localMatrix = parent->getWorldMatrix().inverse() * localMatrix;
  const PhTransformf local(localMatrix);
  node->transform().setPosition(local.position());
  node->transform().setRotation(local.rotation());
}

void PhScene3d::setBodyWorldPoses(
    std::vector<std::pair<std::string, PhTransformf>> worldPoses) {
  struct PendingPose {
    PhNode3d *node = nullptr;
    PhTransformf worldPose;
    size_t depth = 0;
  };

  std::vector<PendingPose> pending;
  pending.reserve(worldPoses.size());
  for (auto &[nodeId, worldPose] : worldPoses) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(nodeId));
    if (!node)
      continue;
    size_t depth = 0;
    for (auto *parent = node->getParent(); parent; parent = parent->getParent())
      ++depth;
    pending.push_back({node, std::move(worldPose), depth});
  }
  std::stable_sort(
      pending.begin(), pending.end(),
      [](const auto &a, const auto &b) { return a.depth < b.depth; });
  for (const auto &pose : pending)
    setBodyWorldPose(pose.node->getId(), pose.worldPose);
}

void PhScene3d::applyPhysicsWriteBack(const PhPhysicsWriteBack &writeBack) {
  std::vector<std::pair<std::string, PhTransformf>> worldPoses;
  worldPoses.reserve(writeBack.bodies.size());
  for (const auto &body : writeBack.bodies) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(body.nodeId));
    if (!node)
      continue;
    if (body.hasTransform) {
      if (body.transformIsWorld) {
        worldPoses.emplace_back(body.nodeId, body.worldTransform);
      } else {
        node->transform().setPosition(body.localTransform.position());
        node->transform().setRotation(body.localTransform.rotation());
      }
    }
    if (body.hasVelocity) {
      if (auto *rigidBody = node->getComponent<PhRigidBodyComponent3d>()) {
        if (body.bodyId.empty() || rigidBody->getId() == body.bodyId) {
          rigidBody->setLinearVelocity(body.linearVelocity);
          rigidBody->setAngularVelocity(body.angularVelocity);
        }
      }
    }
  }
  setBodyWorldPoses(std::move(worldPoses));
  for (const auto &deformable : writeBack.deformables) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(deformable.nodeId));
    if (!node)
      continue;
    auto *component = node->getComponent<PhDeformableComponent3d>();
    if (!component || (!deformable.deformableId.empty() &&
                       component->getId() != deformable.deformableId))
      continue;
    component->applyWorldVertices(deformable.worldVertices);
  }
}

PH_REGISTRATION {
  PhType<PhScene3d>("Scene3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhScene>()
      .type_meta(PhMeta::SceneKind, "3D")
      .type_meta(PhMeta::AssetIcon, "cube")
      .type_meta(PhMeta::AssetColor, "#569cd6")
      .readonly_property("rootNode",
                         [](const PhScene3d &s) {
                           return const_cast<PhNode3d *>(s.getRootNode());
                         })
      .readonly_property("componentTypeNames",
                         &PhScene3d::getComponentTypeNames)
      .readonly_property("componentTypeCatalog",
                         &PhScene3d::getComponentTypeCatalog)
      .readonly_property("lights", &PhScene3d::getLights)
      .property(
          "clearColor", [](const PhScene3d &s) { return s.getClearColor(); },
          [](PhScene3d &s, const PhColor &v) { s.setClearColor(v); })
      .property(
          "ambientLight",
          [](const PhScene3d &s) { return s.getAmbientLight(); },
          [](PhScene3d &s, const PhColor &v) { s.setAmbientLight(v); })
      .method("getRootNode",
              static_cast<PhNode3d *(PhScene3d::*)()>(&PhScene3d::getRootNode))
      .method("createNode", &PhScene3d::createNode)
      .params({"name"})
      .defaults({"Node"})
      .method("createNodeWithComponent", &PhScene3d::createNodeWithComponent)
      .params({"componentTypeName", "name"})
      .defaults({std::string()})
      .method("createNodeWithComponentProperties",
              &PhScene3d::createNodeWithComponentProperties)
      .params({"componentTypeName", "properties", "name"})
      .defaults({std::string()})
      .method("getComponentTypeNames", &PhScene3d::getComponentTypeNames)
      .method("getComponentTypeCatalog", &PhScene3d::getComponentTypeCatalog)
      .method("describeComponentType", &PhScene3d::describeComponentType)
      .params({"typeName"})
      .method("setRuntimeCamera", &PhScene3d::setRuntimeCamera)
      .params({"camera"})
      .method("getRuntimeCamera",
              static_cast<PhCameraComponent3d *(PhScene3d::*)()>(
                  &PhScene3d::getRuntimeCamera))
      .method("getLights", &PhScene3d::getLights);
}
