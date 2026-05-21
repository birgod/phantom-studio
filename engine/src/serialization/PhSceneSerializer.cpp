#include "PhSceneSerializer.hpp"
#include "PhAssetServer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhFile.hpp"
#include "PhImage.hpp"
#include "PhLightComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhQuaternion.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3d.hpp"
#include "PhSceneContainer3d.hpp"
#include "PhTexture.hpp"
#include "PhTransform.hpp"
#include "PhUnlitMaterial3d.hpp"
#include "PhVector.hpp"
#include <cstring>
#include <functional>
#include <iostream>
#include <sstream>
#include <yaml-cpp/yaml.h>

// ============================================================================
// Helpers
// ============================================================================

static YAML::Node colorToYaml(const PhColor &c) {
  YAML::Node n;
  n.push_back(c.r);
  n.push_back(c.g);
  n.push_back(c.b);
  n.push_back(c.a);
  return n;
}

static PhColor yamlToColor(const YAML::Node &n) {
  if (!n.IsSequence() || n.size() < 4)
    return PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  return PhColor(n[0].as<float>(), n[1].as<float>(), n[2].as<float>(),
                 n[3].as<float>());
}

static YAML::Node vec3ToYaml(const PhVector3f &v) {
  YAML::Node n;
  n.push_back(v.x());
  n.push_back(v.y());
  n.push_back(v.z());
  return n;
}

static PhVector3f yamlToVec3(const YAML::Node &n) {
  if (!n.IsSequence() || n.size() < 3)
    return PhVector3f::Zero();
  return PhVector3f(n[0].as<float>(), n[1].as<float>(), n[2].as<float>());
}

static YAML::Node quatToYaml(const PhQuaternionf &q) {
  YAML::Node n;
  n.push_back(q.x());
  n.push_back(q.y());
  n.push_back(q.z());
  n.push_back(q.w());
  return n;
}

static PhQuaternionf yamlToQuat(const YAML::Node &n) {
  if (!n.IsSequence() || n.size() < 4)
    return PhQuaternionf::Identity();
  PhQuaternionf q;
  q.x() = n[0].as<float>();
  q.y() = n[1].as<float>();
  q.z() = n[2].as<float>();
  q.w() = n[3].as<float>();
  return q;
}

// ============================================================================
// Helpers
// ============================================================================

static std::shared_ptr<PhUnlitMaterial3d> createDefaultMaterial() {
  auto mat = std::make_shared<PhUnlitMaterial3d>();
  auto img = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
  uint8_t white[4] = {255, 255, 255, 255};
  std::memcpy(img->data(), white, 4);
  auto tex = std::make_shared<PhTexture>();
  tex->setImage(img);
  tex->prepareGpuResources();
  mat->setColorMap(tex);
  return mat;
}

// ============================================================================
// Component serialization
// ============================================================================

static YAML::Node serializeComponent(const PhComponent3d *comp) {
  YAML::Node n;
  n["enabled"] = comp->isEnabled();

  if (const auto *cam = dynamic_cast<const PhCameraComponent3d *>(comp)) {
    n["type"] = "PhCameraComponent3d";
    n["fov"] = cam->getFieldOfView();
    n["aspect_ratio"] = cam->getAspectRatio();
    n["near_plane"] = cam->getNearPlane();
    n["far_plane"] = cam->getFarPlane();
    n["projection"] = (cam->getProjectionType() ==
                       PhCameraComponent3d::ProjectionType::Orthographic)
                          ? "Orthographic"
                          : "Perspective";
  } else if (const auto *light =
                 dynamic_cast<const PhLightComponent3d *>(comp)) {
    n["type"] = "PhLightComponent3d";
    n["color"] = colorToYaml(light->getColor());
    n["intensity"] = light->getIntensity();
    switch (light->getLightType()) {
    case PhLightComponent3d::LightType::Directional:
      n["light_type"] = "Directional";
      break;
    case PhLightComponent3d::LightType::Point:
      n["light_type"] = "Point";
      break;
    case PhLightComponent3d::LightType::Spot:
      n["light_type"] = "Spot";
      break;
    }
  } else if (const auto *mr =
                 dynamic_cast<const PhMeshRendererComponent3d *>(comp)) {
    n["type"] = "PhMeshRendererComponent3d";
    n["cast_shadows"] = mr->getCastShadows();
    n["receive_shadows"] = mr->getReceiveShadows();
    auto sceneContainer = mr->getSceneContainer();
    n["scene_container_id"] = sceneContainer ? sceneContainer->getId() : "";
    if (!mr->getPrimitiveIds().empty()) {
      YAML::Node primitiveIds;
      for (const auto &id : mr->getPrimitiveIds()) {
        primitiveIds.push_back(id);
      }
      n["primitive_ids"] = primitiveIds;
    }
  } else {
    n["type"] = "Unknown";
  }
  return n;
}

static bool isComponentType(const std::string &type, const char *current,
                            const char *legacy) {
  return type == current || type == legacy;
}

static std::shared_ptr<PhComponent3d> deserializeComponent(const YAML::Node &n,
                                                           PhResourceServer *rs,
                                                           PhAssetServer *as) {
  const std::string type = n["type"] ? n["type"].as<std::string>() : "";

  if (isComponentType(type, "PhCameraComponent3d", "PhCamera3d")) {
    auto cam = std::make_shared<PhCameraComponent3d>();
    float fov = n["fov"] ? n["fov"].as<float>() : 60.0f;
    float aspect =
        n["aspect_ratio"] ? n["aspect_ratio"].as<float>() : 16.0f / 9.0f;
    float near = n["near_plane"] ? n["near_plane"].as<float>() : 0.1f;
    float far = n["far_plane"] ? n["far_plane"].as<float>() : 1000.0f;
    std::string proj =
        n["projection"] ? n["projection"].as<std::string>() : "Perspective";
    if (proj == "Orthographic")
      cam->setOrthographic(-10, 10, -10, 10, near, far);
    else
      cam->setPerspective(fov, aspect, near, far);
    cam->setEnabled(n["enabled"] ? n["enabled"].as<bool>() : true);
    return cam;

  } else if (isComponentType(type, "PhLightComponent3d", "PhLight3d")) {
    auto light = std::make_shared<PhLightComponent3d>();
    if (n["color"])
      light->setColor(yamlToColor(n["color"]));
    light->setIntensity(n["intensity"] ? n["intensity"].as<float>() : 1.0f);
    std::string lt =
        n["light_type"] ? n["light_type"].as<std::string>() : "Directional";
    if (lt == "Point")
      light->setLightType(PhLightComponent3d::LightType::Point);
    else if (lt == "Spot")
      light->setLightType(PhLightComponent3d::LightType::Spot);
    else
      light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setEnabled(n["enabled"] ? n["enabled"].as<bool>() : true);
    return light;

  } else if (isComponentType(type, "PhMeshRendererComponent3d",
                             "PhMeshRenderer3d")) {
    auto mr = std::make_shared<PhMeshRendererComponent3d>();
    mr->setCastShadows(n["cast_shadows"] ? n["cast_shadows"].as<bool>() : true);
    mr->setReceiveShadows(n["receive_shadows"] ? n["receive_shadows"].as<bool>()
                                               : true);
    const YAML::Node sceneContainerIdNode = n["scene_container_id"];
    if (rs && sceneContainerIdNode) {
      std::string sceneContainerId = sceneContainerIdNode.as<std::string>();
      if (!sceneContainerId.empty()) {
        auto sceneContainer = rs->create<PhSceneContainer3d>(sceneContainerId);
        if (sceneContainer && !sceneContainer->isLoaded() && as) {
          const PhAsset *asset = as->getById(sceneContainerId);
          if (asset)
            sceneContainer->loadFromFile(PhAssetServer::resolveSource(*asset));
        }
        mr->setSceneContainer(sceneContainer);
        if (n["primitive_ids"] && n["primitive_ids"].IsSequence()) {
          std::vector<std::string> primitiveIds;
          for (const auto &primitiveId : n["primitive_ids"]) {
            primitiveIds.push_back(primitiveId.as<std::string>());
          }
          mr->setPrimitiveIds(std::move(primitiveIds));
        }
        mr->setMaterial(createDefaultMaterial());
      }
    }
    mr->setEnabled(n["enabled"] ? n["enabled"].as<bool>() : true);
    return mr;
  }

  return nullptr;
}

// ============================================================================
// Node serialization (recursive)
// ============================================================================

static bool shouldSerializeNode(const PhNode3d *node) {
  return node && !node->hasFlag(PhNodeFlag::NotSerializable);
}

static YAML::Node serializeNode(const PhNode3d *node) {
  YAML::Node n;
  n["name"] = node->getName();
  n["active"] = node->isActive();
  n["tag"] = node->getTag();
  n["layer"] = node->getLayer();
  if (node->getFlags() != 0)
    n["flags"] = node->getFlags();

  const auto &t = node->transform();
  n["position"] = vec3ToYaml(t.position());
  n["rotation"] = quatToYaml(t.rotation());
  n["scale"] = vec3ToYaml(t.scale());

  YAML::Node comps(YAML::NodeType::Sequence);
  for (auto *comp : node->getAllComponents())
    comps.push_back(serializeComponent(comp));
  n["components"] = comps;

  YAML::Node children(YAML::NodeType::Sequence);
  for (size_t i = 0; i < node->getChildCount(); ++i) {
    auto *child = node->getChild(i);
    if (shouldSerializeNode(child))
      children.push_back(serializeNode(child));
  }
  n["children"] = children;

  return n;
}

static PhNode3d *deserializeNode(const YAML::Node &n, PhResourceServer *rs,
                                 PhAssetServer *as) {
  auto *node = new PhNode3d(n["name"] ? n["name"].as<std::string>() : "Node");
  node->setActive(n["active"] ? n["active"].as<bool>() : true);
  node->setTag(n["tag"] ? n["tag"].as<std::string>() : "");
  node->setLayer(n["layer"] ? n["layer"].as<uint32_t>() : 0u);
  node->setFlags(n["flags"] ? n["flags"].as<uint32_t>() : 0u);

  auto &t = node->transform();
  if (n["position"])
    t.setPosition(yamlToVec3(n["position"]));
  if (n["rotation"])
    t.setRotation(yamlToQuat(n["rotation"]));
  if (n["scale"])
    t.setScale(yamlToVec3(n["scale"]));

  if (n["components"] && n["components"].IsSequence()) {
    for (const auto &c : n["components"]) {
      auto comp = deserializeComponent(c, rs, as);
      if (comp)
        node->addComponent(comp);
    }
  }

  if (n["children"] && n["children"].IsSequence()) {
    for (const auto &ch : n["children"]) {
      auto *child = deserializeNode(ch, rs, as);
      if (child)
        node->addChild(child);
    }
  }

  return node;
}

// ============================================================================
// Public API
// ============================================================================

std::string PhSceneSerializer::serializeToYaml(const PhScene3d &scene) {
  YAML::Node root;
  root["name"] = scene.getName();
  root["clear_color"] = colorToYaml(scene.getClearColor());
  root["ambient_light"] = colorToYaml(scene.getAmbientLight());

  YAML::Node nodes(YAML::NodeType::Sequence);
  const auto *rootNode = scene.getRootNode();
  for (size_t i = 0; i < rootNode->getChildCount(); ++i) {
    auto *node = rootNode->getChild(i);
    if (shouldSerializeNode(node))
      nodes.push_back(serializeNode(node));
  }
  root["nodes"] = nodes;

  std::ostringstream ss;
  ss << root;
  return ss.str();
}

bool PhSceneSerializer::deserializeFromYaml(PhScene3d &scene,
                                            const std::string &yaml,
                                            PhResourceServer *rs,
                                            PhAssetServer *as) {
  try {
    YAML::Node root = YAML::Load(yaml);

    scene.setName(root["name"] ? root["name"].as<std::string>() : "Scene");
    if (root["clear_color"])
      scene.setClearColor(yamlToColor(root["clear_color"]));
    if (root["ambient_light"])
      scene.setAmbientLight(yamlToColor(root["ambient_light"]));

    auto *rootNode = scene.getRootNode();
    while (rootNode->getChildCount() > 0)
      rootNode->removeChild(rootNode->getChild(0));

    if (root["nodes"] && root["nodes"].IsSequence()) {
      for (const auto &n : root["nodes"]) {
        auto *node = deserializeNode(n, rs, as);
        if (node)
          rootNode->addChild(node);
      }
    }

    // Restore active camera: find first PhCameraComponent3d in the hierarchy
    if (!scene.getActiveCamera()) {
      std::function<PhCameraComponent3d *(PhNode3d *)> findCamera =
          [&](PhNode3d *node) -> PhCameraComponent3d * {
        for (auto *comp : node->getAllComponents())
          if (auto *cam = dynamic_cast<PhCameraComponent3d *>(comp))
            return cam;
        for (size_t i = 0; i < node->getChildCount(); ++i)
          if (auto *cam = findCamera(node->getChild(i)))
            return cam;
        return nullptr;
      };
      if (auto *cam = findCamera(rootNode))
        scene.setActiveCamera(cam);
    }

    return true;
  } catch (const std::exception &e) {
    std::cerr << "PhSceneSerializer: parse error: " << e.what() << std::endl;
    return false;
  }
}

bool PhSceneSerializer::saveToFile(const PhScene3d &scene,
                                   const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(serializeToYaml(scene));
}

bool PhSceneSerializer::loadFromFile(PhScene3d &scene, const std::string &path,
                                     PhResourceServer *rs, PhAssetServer *as) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return false;
  return deserializeFromYaml(scene, file.readAll(), rs, as);
}
