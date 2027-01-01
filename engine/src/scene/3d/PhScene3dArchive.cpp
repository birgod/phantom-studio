#include "scene/3d/PhScene3dArchive.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhRef.hpp"
#include "math/PhTransform.hpp"
#include "os/PhFile.hpp"
#include "physics/PhCollisionShapeSize.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhCopyPlaces3dResource.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhMeshMotion3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhModelNodeFolding.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhBonesComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhMovingMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhIdRemap.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <unordered_set>

namespace {

PhArchiveRefResolver makeResolver(PhResourceServer *rs, PhAssetServer *as,
                                  PhArchiveRefTable *capture = nullptr,
                                  const PhArchiveRefTable *lookup = nullptr) {
  return PhSceneNodeArchive::resolver(rs, as, capture, lookup);
}

std::unique_ptr<PhSceneNode> makeNode3d() {
  return std::make_unique<PhNode3d>();
}

PhArchive saveNodeImpl(const PhNode3d &node, const PhArchiveRefResolver &refs) {
  return PhSceneNodeArchive::saveNode(node, refs);
}

std::unique_ptr<PhNode3d> createNodeImpl(const PhArchive &node,
                                         const PhArchiveRefResolver &refs) {
  return std::unique_ptr<PhNode3d>(static_cast<PhNode3d *>(
      PhSceneNodeArchive::createNode(node, refs, makeNode3d).release()));
}

void restoreChildrenImpl(PhNode3d &parent, const PhArchive *children,
                         const PhArchiveRefResolver &refs) {
  PhSceneNodeArchive::restoreChildren(parent, children, refs, makeNode3d);
}

} // namespace

namespace {

// One mesh (geometry) + renderer (materials) pair per primitive, referencing
// the container's published mesh + material (which already carry stable global
// ids). Split mirrors Unity's MeshFilter/MeshRenderer.
void addPrimitiveComponents(PhNode3d &node,
                            const PhSceneContainer3dResource &container,
                            const PhSceneContainer3dResource::Primitive &prim,
                            const std::string &skinId,
                            const std::string &placesId) {
  auto meshResource = container.findMesh(prim.meshId);
  if (auto places = container.findPlaces(placesId)) {
    auto copies = std::make_shared<PhMeshCopiesComponent3d>();
    copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Given,
                   "layout");
    copies->setPlacement(PhRef<PhCopyPlaces3dResource>(std::move(places)));
    copies->setMesh(PhRef<PhMesh3dResource>(std::move(meshResource)));
    if (auto surface = std::dynamic_pointer_cast<PhSurfaceMaterial3dResource>(
            container.findMaterial(prim.materialId)))
      copies->setMaterials({std::move(surface)});
    node.addComponent(std::move(copies));
    return;
  }
  const bool morphs =
      meshResource && !meshResource->mesh()->morphTargets().empty();
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::move(meshResource)));
  node.addComponent(std::move(mesh));
  // Its blend shapes, at the weights the file gives them.
  if (morphs)
    node.addComponent(std::make_shared<PhMorphTargetsComponent3d>());

  if (auto motion = container.findMotion(prim.motionId)) {
    auto moving = std::make_shared<PhMovingMeshComponent3d>();
    moving->setMotion(PhRef<PhMeshMotion3dResource>(std::move(motion)));
    node.addComponent(std::move(moving));
  }

  // Its skeleton is the model's root, set once the whole model is built.
  if (auto skin = container.findSkin(skinId)) {
    auto skinComponent = std::make_shared<PhSkinComponent3d>();
    skinComponent->setSkin(PhRef<PhSkin3dResource>(std::move(skin)));
    node.addComponent(std::move(skinComponent));
  }

  auto mr = std::make_shared<PhMeshRendererComponent3d>();
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  if (auto mat = container.findMaterial(prim.materialId))
    materials.push_back(std::move(mat));
  mr->setMaterials(std::move(materials));
  node.addComponent(std::move(mr));
}

std::shared_ptr<PhCameraComponent3d> makeCamera(const Ph3dDecodeCamera &from) {
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(from.fieldOfView, from.nearPlane, from.farPlane);
  // It says the shape of its picture, not how many pixels it has.
  constexpr int kHeight = 1080;
  camera->setResolution(
      {std::max(1, static_cast<int>(std::lround(kHeight * from.aspectRatio))),
       kHeight});
  camera->setLensShift(from.lensShift);
  return camera;
}

std::shared_ptr<PhLightComponent3d> makeLight(const Ph3dDecodeLight &from) {
  using Type = PhLightComponent3d::LightType;
  using Kind = Ph3dDecodeLight::Kind;
  auto light = std::make_shared<PhLightComponent3d>();
  light->setLightType(from.kind == Kind::Directional ? Type::Directional
                      : from.kind == Kind::Spot      ? Type::Spot
                      : from.kind == Kind::Rectangle ? Type::Rectangle
                      : from.kind == Kind::Disk      ? Type::Disk
                                                     : Type::Point);
  light->setColor(from.color);
  light->setIntensity(from.intensity);
  if (from.isInUnits)
    light->setUnit(from.kind == Kind::Directional
                       ? PhLightComponent3d::LightUnit::Lux
                       : PhLightComponent3d::LightUnit::Candela);
  light->setRange(from.range);
  light->setSpotAngle(from.spotAngle);
  light->setInnerSpotAngle(from.innerSpotAngle);
  light->setAreaWidth(from.size.x());
  light->setAreaHeight(from.size.y());
  light->setCastShadows(from.castShadows);
  return light;
}

// The nodes built, by the container's ids of them.
using MadeNodes = std::unordered_map<std::string, PhNode3d *>;

void addDrive(PhNode3d &node, const std::shared_ptr<PhJointComponent3d> &joint,
              const Ph3dDecodePhysics::Drive &drive) {
  auto actuator = std::make_shared<PhActuatorComponent3d>();
  actuator->setName(joint->name());
  actuator->setTargetJoint(PhRef<PhJointComponent3d>(joint));
  const bool servo = drive.stiffness > 0.0f;
  actuator->setActuatorType(servo ? PhPhysicsActuatorType::Position
                                  : PhPhysicsActuatorType::Velocity);
  actuator->setGain(servo ? drive.stiffness : drive.damping);
  if (servo)
    actuator->setDamping(drive.damping);
  if (drive.maxForce > 0.0f) {
    actuator->setForceMin(-drive.maxForce);
    actuator->setForceMax(drive.maxForce);
  }
  actuator->setControl(drive.target);
  node.addComponent(std::move(actuator));
}

// What puts a collider where the file says, as large as it says: in the frame
// of its node, whose scale that leaves out and the scene does not.
PhTransformf colliderAt(const PhNode3d &node,
                        const Ph3dDecodePhysics::Collider &source) {
  PhTransformf at;
  at.setPosition(source.position);
  at.setRotation(source.rotation);
  const PhMatrix4f world = node.worldMatrix();
  PhQuaternionf turned = PhQuaternionf::Identity();
  for (const PhNode3d *n = &node; n; n = n->parent())
    turned = n->transform().rotation() * turned;
  PhTransformf frame = phPhysicsPlace(world, turned);
  if (frame.scale() == PhVector3f(1.0f, 1.0f, 1.0f))
    return at;
  frame.setScale({1.0f, 1.0f, 1.0f});
  const Eigen::Matrix4f back = world.toEigen().inverse();
  if (!back.allFinite())
    return at;
  PhTransformf own = phPhysicsPlace(
      PhMatrix4f(Eigen::Matrix4f(back * frame.toMatrix().toEigen() *
                                 at.toMatrix().toEigen())),
      source.rotation);
  // Askew, it would not be quite that.
  const Eigen::Vector3f large = (world.toEigen().topLeftCorner<3, 3>() *
                                 own.rotation().toEigen().toRotationMatrix())
                                    .colwise()
                                    .norm()
                                    .transpose();
  PhVector3f scale = own.scale();
  for (int axis = 0; axis < 3; ++axis)
    scale(axis) = std::copysign(1.0f / large(axis), scale(axis));
  own.setScale(scale);
  return own;
}

// What the file says of how its nodes move and meet, as components on them.
void addContainerPhysics(const PhSceneContainer3dResource &container,
                         const MadeNodes &made, PhNode3d &root) {
  const Ph3dDecodePhysics &physics = container.physics();
  if (physics.empty())
    return;
  const auto nodeOf = [&](int index) -> PhNode3d * {
    const auto it = made.find(PhSceneContainer3dResource::nodeIdOf(index));
    return it == made.end() ? nullptr : it->second;
  };
  if (physics.gravity) {
    auto world = std::make_shared<PhPhysicsWorldComponent3d>();
    world->setGravity(*physics.gravity);
    root.addComponent(std::move(world));
  }

  std::vector<std::shared_ptr<PhRigidBodyComponent3d>> bodies;
  for (const Ph3dDecodePhysics::Body &source : physics.bodies) {
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(source.motion);
    body->setMass(source.mass);
    body->setCenterOfMass(source.centerOfMass);
    body->setInertiaDiagonal(source.inertiaDiagonal);
    body->setInertiaRotation(source.inertiaRotation);
    body->setLinearVelocity(source.linearVelocity);
    body->setAngularVelocity(source.angularVelocity);
    body->setStartAsleep(source.startAsleep);
    if (PhNode3d *node = nodeOf(source.node))
      node->addComponent(body);
    else
      body.reset();
    bodies.push_back(std::move(body));
  }
  const auto bodyOf = [&](int index) {
    return index >= 0 && index < static_cast<int>(bodies.size()) ? bodies[index]
                                                                 : nullptr;
  };
  for (size_t i = 0; i < bodies.size(); ++i) {
    std::vector<std::string> passes;
    for (const int other : physics.bodies[i].passes)
      if (const auto body = bodyOf(other))
        passes.push_back(body->id());
    if (bodies[i] && !passes.empty())
      bodies[i]->setCollisionExclusions(std::move(passes));
  }

  for (const Ph3dDecodePhysics::Collider &source : physics.colliders) {
    PhNode3d *node = nodeOf(source.node);
    auto shape = container.collisionShape(source.shape);
    if (!node || !shape)
      continue;
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setName(shape->name());
    collider->setShape(PhRef<PhCollisionShapeResource>(std::move(shape)));
    collider->setMaterial(PhRef<PhPhysicsMaterialResource>(
        container.collisionSurface(source.surface)));
    collider->setLocalTransform(colliderAt(*node, source));
    collider->setLayer(source.layer);
    collider->setMask(source.mask);
    node->addComponent(std::move(collider));
  }

  for (const Ph3dDecodePhysics::Joint &source : physics.joints) {
    const auto body = bodyOf(source.body);
    const auto to = bodyOf(source.to);
    if (!body || !to)
      continue;
    auto joint = std::make_shared<PhJointComponent3d>();
    if (!source.name.empty())
      joint->setName(source.name);
    joint->setJointType(source.type);
    joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(to));
    joint->setAnchor(source.anchor);
    joint->setAxis(source.axis);
    joint->setLowerLimit(source.lowerLimit);
    joint->setUpperLimit(source.upperLimit);
    joint->setBreakForce(source.breakForce);
    joint->setBreakTorque(source.breakTorque);
    PhNode3d &node = *nodeOf(physics.bodies[source.body].node);
    node.addComponent(joint);
    if (source.drive)
      addDrive(node, joint, *source.drive);
  }
}

// The nodes to build, by the container's ids of them.
using NodesById =
    std::unordered_map<std::string, const PhSceneContainer3dResource::Node *>;

std::unique_ptr<PhNode3d> buildContainerNode(
    const PhSceneContainer3dResource &container, const NodesById &nodes,
    const PhSceneContainer3dResource::Node &cnode, MadeNodes &made) {
  auto node = std::make_unique<PhNode3d>(cnode.name);
  made[cnode.id] = node.get();
  node->transform() = cnode.transform;
  if (const auto *entry = container.findCamera(cnode.cameraId))
    node->addComponent(makeCamera(entry->camera));
  if (const auto *entry = container.findLight(cnode.lightId))
    node->addComponent(makeLight(entry->light));

  // Single bare primitive: render on this node directly; otherwise give each
  // primitive its own child node (one mesh per node).
  if (PhSceneContainer3dResource::drawsOnItself(cnode.primitiveIds.size(),
                                                cnode.childIds.size())) {
    if (const auto *prim = container.findPrimitive(cnode.primitiveIds[0]))
      addPrimitiveComponents(*node, container, *prim, cnode.skinId,
                             cnode.placesId);
  } else {
    for (const auto &primId : cnode.primitiveIds) {
      const auto *prim = container.findPrimitive(primId);
      if (!prim)
        continue;
      auto *child = node->createChild(
          PhSceneContainer3dResource::primitiveNodeName(prim->id));
      addPrimitiveComponents(*child, container, *prim, cnode.skinId,
                             cnode.placesId);
    }
  }

  for (const auto &childId : cnode.childIds)
    if (const auto child = nodes.find(childId); child != nodes.end())
      node->addChild(
          buildContainerNode(container, nodes, *child->second, made));

  return node;
}

// What makes a model move once it is built: its skins bend under its root, and
// its first animation plays there, the others there to be gone over to.
std::unique_ptr<PhNode3d>
rigContainerNode(const PhSceneContainer3dResource &container,
                 const MadeNodes &made, std::unique_ptr<PhNode3d> root) {
  if (!root)
    return nullptr;
  addContainerPhysics(container, made, *root);
  const std::function<void(PhNode3d &)> walk = [&](PhNode3d &node) {
    for (auto *skin : node.getComponents<PhSkinComponent3d>())
      skin->setSkeleton(PhRef<PhNode3d>(root.get()));
    for (auto *child : node.children())
      walk(*child);
  };
  walk(*root);
  // A skeleton with nothing to draw (a BVH) shows its bones, or nothing in
  // the scene says where it is.
  if (container.primitives().empty())
    root->addComponent(std::make_shared<PhBonesComponent3d>());
  if (!container.animations().empty()) {
    auto animation = std::make_shared<PhAnimationComponent3d>();
    std::vector<PhAnimationHost::Clip> clips;
    for (const auto &each : container.animations())
      clips.push_back(each.clip);
    animation->setClip(clips.front());
    // The one alone is `clip` already: a list of it would only be a row more.
    if (clips.size() > 1)
      animation->setClips(std::move(clips));
    root->addComponent(std::move(animation));
  }
  return root;
}

std::unique_ptr<PhNode3d>
buildContainer(const PhSceneContainer3dResource &container) {
  const bool folds = container.foldEmptyNodes() && container.isFoldable();
  const auto nodes = folds ? phFoldedModelNodes(container) : container.nodes();
  if (nodes.empty()) {
    // No explicit hierarchy: synthesize one node holding every primitive.
    if (container.primitives().empty())
      return nullptr;
    PhSceneContainer3dResource::Node synthetic;
    synthetic.name = "Model";
    for (const auto &prim : container.primitives())
      synthetic.primitiveIds.push_back(prim.id);
    MadeNodes made;
    return buildContainerNode(container, {}, synthetic, made);
  }

  // Roots = nodes never referenced as another node's child.
  std::unordered_set<std::string> childIds;
  NodesById byId;
  for (const auto &n : nodes) {
    byId.emplace(n.id, &n);
    for (const auto &c : n.childIds)
      childIds.insert(c);
  }
  std::vector<const PhSceneContainer3dResource::Node *> roots;
  for (const auto &n : nodes)
    if (!childIds.contains(n.id))
      roots.push_back(&n);
  if (roots.empty())
    return nullptr;

  MadeNodes made;
  if (roots.size() == 1) {
    auto root = buildContainerNode(container, byId, *roots[0], made);
    return rigContainerNode(container, made, std::move(root));
  }

  // Multiple roots: wrap them under one node.
  auto wrapper = std::make_unique<PhNode3d>("Model");
  for (const auto *root : roots)
    wrapper->addChild(buildContainerNode(container, byId, *root, made));
  return rigContainerNode(container, made, std::move(wrapper));
}

} // namespace

std::unique_ptr<PhNode3d> PhScene3dArchive::instantiateContainer(
    const PhSceneContainer3dResource &container) {
  std::unique_ptr<PhNode3d> root = buildContainer(container);
  if (!root)
    return nullptr;
  container.finishInstance(*root);
  // As someone who scales the whole model by hand would.
  if (const float scale = container.scale(); scale != 1.0f) {
    PhTransformf &at = root->transform();
    at.setPosition(at.position() * scale);
    at.setScale(at.scale() * scale);
  }
  return root;
}

PhArchive PhScene3dArchive::saveNode(const PhNode3d &node) {
  return PhSceneNodeArchive::saveForCopy(node, makeResolver(nullptr, nullptr));
}

std::unique_ptr<PhNode3d> PhScene3dArchive::createNode(const PhArchive &node) {
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  std::unique_ptr<PhNode3d> root = createNodeImpl(node, refs);
  refs.runDeferred(); // reconnect references within the just-built subtree
  return root;
}

std::unique_ptr<PhNode3d>
PhScene3dArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  std::unique_ptr<PhNode3d> root = createNodeImpl(fresh, refs);
  refs.runDeferred();
  return root;
}

PhArchive PhScene3dArchive::saveComponent(const PhComponent3d &component) {
  PhTypeInfo *type = component.typeInfo();
  if (!type)
    return {};
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  return PhReflectionArchive::save(const_cast<PhComponent3d *>(&component),
                                   type, &refs);
}

std::shared_ptr<PhComponent3d>
PhScene3dArchive::instantiateComponent(const PhArchive &component) {
  PhArchive fresh = component;
  PhIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  PhVariant created = PhReflectionArchive::create(fresh, &refs);
  refs.runDeferred();
  return PhVariantCast::convert<std::shared_ptr<PhComponent3d>>(created)
      .value_or(nullptr);
}

PhArchive PhScene3dArchive::saveScene(const PhScene3d &scene,
                                      PhArchiveRefTable *refsOut) {
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr, refsOut);
  PhArchive root =
      PhReflectionArchive::save(const_cast<PhScene3d *>(&scene),
                                PhTypeRegistry::getType<PhScene3d>(), &refs);
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed.
  root.remove("name");

  PhArchive nodes = PhArchive::array();
  for (auto *child : scene.rootNode()->children())
    if (!child->hasFlag(PhNodeFlag::NotSerializable))
      nodes.push(saveNodeImpl(*child, refs));
  root["nodes"] = std::move(nodes);
  return root;
}

bool PhScene3dArchive::loadScene(PhScene3d &scene, const PhArchive &node,
                                 PhResourceServer *rs, PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(rs, as);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhScene3d>(), node,
                            &refs);

  auto *root = scene.rootNode();
  while (root->childCount() > 0)
    root->takeChild(root->getChild(0));

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createNodeImpl(elem, refs))
        root->addChild(std::move(child));

  // Now every object exists and is registered, so references that pointed at
  // objects not yet built on the first pass can be reconnected.
  refs.runDeferred();

  if (!scene.runtimeCamera())
    if (auto *cam = root->getComponentInChildren<PhCameraComponent3d>())
      scene.setRuntimeCamera(cam);

  return true;
}

bool PhScene3dArchive::instantiateScene(PhScene3d &scene, const PhArchive &node,
                                        PhResourceServer *rs,
                                        PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchive fresh = node;
  PhIdRemap::freshen(fresh);
  return loadScene(scene, fresh, rs, as);
}

bool PhScene3dArchive::restoreScene(PhScene3d &scene, const PhArchive &node,
                                    const PhArchiveRefTable *refsIn,
                                    PhResourceServer *rs, PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(rs, as, nullptr, refsIn);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhScene3d>(), node,
                            &refs);

  restoreChildrenImpl(*scene.rootNode(), node.find("nodes"), refs);
  refs.runDeferred();

  if (!scene.runtimeCamera())
    if (auto *cam =
            scene.rootNode()->getComponentInChildren<PhCameraComponent3d>())
      scene.setRuntimeCamera(cam);

  return true;
}

namespace {
PhArchive::Format formatForScene(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}
} // namespace

bool PhScene3dArchive::savePrefab(const PhNode3d &node,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveNode(node), formatForScene(path));
}

std::unique_ptr<PhNode3d>
PhScene3dArchive::instantiatePrefab(const std::string &path) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForScene(path));
  if (!node)
    return nullptr;
  return instantiateNode(*node);
}

bool PhScene3dArchive::saveToFile(const PhScene3d &scene,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveScene(scene), formatForScene(path));
}

bool PhScene3dArchive::loadFromFile(PhScene3d &scene, const std::string &path,
                                    PhResourceServer *rs, PhAssetServer *as) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForScene(path));
  if (!node)
    return false;
  return loadScene(scene, *node, rs, as);
}

bool PhScene3dArchive::instantiateSceneFromFile(PhScene3d &scene,
                                                const std::string &path,
                                                PhResourceServer *rs,
                                                PhAssetServer *as) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForScene(path));
  if (!node)
    return false;
  return instantiateScene(scene, *node, rs, as);
}
