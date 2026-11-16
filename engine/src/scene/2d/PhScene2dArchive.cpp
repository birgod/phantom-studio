#include "scene/2d/PhScene2dArchive.hpp"

#include "reflection/PhTypeRegistry.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/PhSceneIdRemap.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

namespace {
std::unique_ptr<PhSceneNode> makeNode2d() {
  return std::make_unique<PhNode2d>();
}

std::unique_ptr<PhNode2d> asNode2d(std::unique_ptr<PhSceneNode> node) {
  return std::unique_ptr<PhNode2d>(static_cast<PhNode2d *>(node.release()));
}

PhArchive::Format formatForScene(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}
} // namespace

PhArchive PhScene2dArchive::saveNode(const PhNode2d &node) {
  return PhSceneNodeArchive::saveNode(node, PhSceneNodeArchive::resolver());
}

std::unique_ptr<PhNode2d> PhScene2dArchive::createNode(const PhArchive &node) {
  PhArchiveRefResolver refs = PhSceneNodeArchive::resolver();
  auto created =
      asNode2d(PhSceneNodeArchive::createNode(node, refs, makeNode2d));
  refs.runDeferred();
  return created;
}

std::unique_ptr<PhNode2d>
PhScene2dArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return createNode(fresh);
}

PhArchive PhScene2dArchive::saveComponent(const PhComponent2d &component) {
  return PhSceneNodeArchive::saveComponent(component);
}

std::shared_ptr<PhComponent2d>
PhScene2dArchive::instantiateComponent(const PhArchive &component) {
  return std::dynamic_pointer_cast<PhComponent2d>(
      PhSceneNodeArchive::instantiateComponent(component));
}

bool PhScene2dArchive::savePrefab(const PhNode2d &node,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveNode(node), formatForScene(path));
}

std::unique_ptr<PhNode2d>
PhScene2dArchive::instantiatePrefab(const std::string &path) {
  const auto node = PhArchiveFile::read(path, formatForScene(path));
  return node ? instantiateNode(*node) : nullptr;
}

PhArchive PhScene2dArchive::saveScene(const PhScene2d &scene,
                                      PhArchiveRefTable *refsOut) {
  return PhSceneNodeArchive::saveScene(scene,
                                       PhTypeRegistry::getType<PhScene2d>(),
                                       *scene.getRootNode(), refsOut);
}

bool PhScene2dArchive::loadScene(PhScene2d &scene, const PhArchive &node,
                                 PhAssetServer *as) {
  return PhSceneNodeArchive::loadScene(
      scene, PhTypeRegistry::getType<PhScene2d>(), *scene.getRootNode(), node,
      makeNode2d, nullptr, as);
}

bool PhScene2dArchive::restoreScene(PhScene2d &scene, const PhArchive &node,
                                    const PhArchiveRefTable *refsIn) {
  return PhSceneNodeArchive::restoreScene(
      scene, PhTypeRegistry::getType<PhScene2d>(), *scene.getRootNode(), node,
      makeNode2d, refsIn);
}

bool PhScene2dArchive::saveToFile(const PhScene2d &scene,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveScene(scene), formatForScene(path));
}

bool PhScene2dArchive::loadFromFile(PhScene2d &scene, const std::string &path,
                                    PhAssetServer *as) {
  const auto node = PhArchiveFile::read(path, formatForScene(path));
  return node && loadScene(scene, *node, as);
}
