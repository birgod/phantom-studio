#include "PhSceneSerializer.hpp"
#include "PhAssetServer.hpp"
#include "PhCamera3d.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include "PhLight3d.hpp"
#include "PhMaterial3d.hpp"
#include "PhPBRMaterial3d.hpp"
#include "PhMeshRenderer3d.hpp"
#include "PhModel3d.hpp"
#include "PhNode3d.hpp"
#include "PhQuaternion.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3d.hpp"
#include "PhTransform.hpp"
#include "PhVector.hpp"
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// ============================================================================
// Helpers: PhColor / PhVector3f ↔ json array
// ============================================================================

static json colorToJson(const PhColor &c) {
  return json::array({c.r, c.g, c.b, c.a});
}

static PhColor jsonToColor(const json &j) {
  if (!j.is_array() || j.size() < 4)
    return PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  return PhColor(j[0].get<float>(), j[1].get<float>(), j[2].get<float>(),
                 j[3].get<float>());
}

static json vec3ToJson(const PhVector3f &v) {
  return json::array({v.x(), v.y(), v.z()});
}

static PhVector3f jsonToVec3(const json &j) {
  if (!j.is_array() || j.size() < 3)
    return PhVector3f::Zero();
  return PhVector3f(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
}

static json quatToJson(const PhQuaternionf &q) {
  return json::array({q.x(), q.y(), q.z(), q.w()});
}

static PhQuaternionf jsonToQuat(const json &j) {
  if (!j.is_array() || j.size() < 4)
    return PhQuaternionf::Identity();
  PhQuaternionf q;
  q.x() = j[0].get<float>();
  q.y() = j[1].get<float>();
  q.z() = j[2].get<float>();
  q.w() = j[3].get<float>();
  return q;
}

// ============================================================================
// Component serialization
// ============================================================================

static json serializeComponent(const PhComponent3d *comp) {
  json j;
  j["enabled"] = comp->isEnabled();

  if (const auto *cam = dynamic_cast<const PhCamera3d *>(comp)) {
    j["type"] = "PhCamera3d";
    j["fov"] = cam->getFieldOfView();
    j["aspect_ratio"] = cam->getAspectRatio();
    j["near_plane"] = cam->getNearPlane();
    j["far_plane"] = cam->getFarPlane();
    j["projection"] = (cam->getProjectionType() ==
                       PhCamera3d::ProjectionType::Orthographic)
                          ? "Orthographic"
                          : "Perspective";
  } else if (const auto *light = dynamic_cast<const PhLight3d *>(comp)) {
    j["type"] = "PhLight3d";
    j["color"] = colorToJson(light->getColor());
    j["intensity"] = light->getIntensity();
    switch (light->getLightType()) {
    case PhLight3d::LightType::Directional:
      j["light_type"] = "Directional";
      break;
    case PhLight3d::LightType::Point:
      j["light_type"] = "Point";
      break;
    case PhLight3d::LightType::Spot:
      j["light_type"] = "Spot";
      break;
    }
  } else if (const auto *mr = dynamic_cast<const PhMeshRenderer3d *>(comp)) {
    j["type"] = "PhMeshRenderer3d";
    j["cast_shadows"] = mr->getCastShadows();
    j["receive_shadows"] = mr->getReceiveShadows();
    auto model = mr->getModel();
    j["model_uuid"] = model ? model->getUuid() : "";
  } else {
    j["type"] = "Unknown";
  }
  return j;
}

static std::shared_ptr<PhComponent3d>
deserializeComponent(const json &j, PhResourceServer *rs, PhAssetServer *as) {
  const std::string type = j.value("type", "");

  if (type == "PhCamera3d") {
    auto cam = std::make_shared<PhCamera3d>();
    float fov = j.value("fov", 60.0f);
    float aspect = j.value("aspect_ratio", 16.0f / 9.0f);
    float near = j.value("near_plane", 0.1f);
    float far = j.value("far_plane", 1000.0f);
    std::string proj = j.value("projection", "Perspective");
    if (proj == "Orthographic")
      cam->setOrthographic(-10, 10, -10, 10, near, far);
    else
      cam->setPerspective(fov, aspect, near, far);
    cam->setEnabled(j.value("enabled", true));
    return cam;

  } else if (type == "PhLight3d") {
    auto light = std::make_shared<PhLight3d>();
    if (j.contains("color"))
      light->setColor(jsonToColor(j["color"]));
    light->setIntensity(j.value("intensity", 1.0f));
    std::string lt = j.value("light_type", "Directional");
    if (lt == "Point")
      light->setLightType(PhLight3d::LightType::Point);
    else if (lt == "Spot")
      light->setLightType(PhLight3d::LightType::Spot);
    else
      light->setLightType(PhLight3d::LightType::Directional);
    light->setEnabled(j.value("enabled", true));
    return light;

  } else if (type == "PhMeshRenderer3d") {
    auto mr = std::make_shared<PhMeshRenderer3d>();
    mr->setCastShadows(j.value("cast_shadows", true));
    mr->setReceiveShadows(j.value("receive_shadows", true));
    if (rs) {
      std::string modelUuid = j.value("model_uuid", "");
      if (!modelUuid.empty()) {
        auto model = rs->create<PhModel3d>(modelUuid);
        if (model && !model->isLoaded() && as) {
          const PhAsset *asset = as->getByUuid(modelUuid);
          if (asset) model->loadFromFile(asset->source);
        }
        mr->setModel(model);
      }
    }
    mr->setEnabled(j.value("enabled", true));
    return mr;
  }

  return nullptr;
}

// ============================================================================
// Node serialization (recursive)
// ============================================================================

static json serializeNode(const PhNode3d *node) {
  json j;
  j["name"] = node->getName();
  j["active"] = node->isActive();
  j["tag"] = node->getTag();
  j["layer"] = node->getLayer();

  const auto &t = node->transform();
  j["position"] = vec3ToJson(t.position());
  j["rotation"] = quatToJson(t.rotation());
  j["scale"] = vec3ToJson(t.scale());

  json comps = json::array();
  for (auto *comp : node->getAllComponents())
    comps.push_back(serializeComponent(comp));
  j["components"] = comps;

  json children = json::array();
  for (size_t i = 0; i < node->getChildCount(); ++i)
    children.push_back(serializeNode(node->getChild(i)));
  j["children"] = children;

  return j;
}

static PhNode3d *deserializeNode(const json &j, PhResourceServer *rs,
                                  PhAssetServer *as) {
  auto *node = new PhNode3d(j.value("name", "Node"));
  node->setActive(j.value("active", true));
  node->setTag(j.value("tag", ""));
  node->setLayer(j.value("layer", 0u));

  auto &t = node->transform();
  if (j.contains("position"))
    t.setPosition(jsonToVec3(j["position"]));
  if (j.contains("rotation"))
    t.setRotation(jsonToQuat(j["rotation"]));
  if (j.contains("scale"))
    t.setScale(jsonToVec3(j["scale"]));

  for (const auto &jc : j.value("components", json::array())) {
    auto comp = deserializeComponent(jc, rs, as);
    if (comp)
      node->addComponent(comp);
  }

  for (const auto &jch : j.value("children", json::array())) {
    auto *child = deserializeNode(jch, rs, as);
    if (child)
      node->addChild(child);
  }

  return node;
}

// ============================================================================
// Public API
// ============================================================================

std::string PhSceneSerializer::serializeToJson(const PhScene3d &scene) {
  json j;
  j["name"] = scene.getName();
  j["clear_color"] = colorToJson(scene.getClearColor());
  j["ambient_light"] = colorToJson(scene.getAmbientLight());

  json nodes = json::array();
  const auto *root = scene.getRootNode();
  for (size_t i = 0; i < root->getChildCount(); ++i)
    nodes.push_back(serializeNode(root->getChild(i)));
  j["nodes"] = nodes;

  return j.dump(2);
}

bool PhSceneSerializer::deserializeFromJson(PhScene3d &scene,
                                            const std::string &jsonStr,
                                            PhResourceServer *rs,
                                            PhAssetServer *as) {
  try {
    json j = json::parse(jsonStr);

    scene.setName(j.value("name", "Scene"));
    if (j.contains("clear_color"))
      scene.setClearColor(jsonToColor(j["clear_color"]));
    if (j.contains("ambient_light"))
      scene.setAmbientLight(jsonToColor(j["ambient_light"]));

    // Remove existing children from root
    auto *root = scene.getRootNode();
    while (root->getChildCount() > 0)
      root->removeChild(root->getChild(0));

    for (const auto &jn : j.value("nodes", json::array())) {
      auto *node = deserializeNode(jn, rs, as);
      if (node)
        root->addChild(node);
    }

    // Restore active camera: find first PhCamera3d in the hierarchy
    if (!scene.getActiveCamera()) {
      std::function<PhCamera3d *(PhNode3d *)> findCamera =
          [&](PhNode3d *node) -> PhCamera3d * {
        for (auto *comp : node->getAllComponents())
          if (auto *cam = dynamic_cast<PhCamera3d *>(comp))
            return cam;
        for (size_t i = 0; i < node->getChildCount(); ++i)
          if (auto *cam = findCamera(node->getChild(i)))
            return cam;
        return nullptr;
      };
      if (auto *cam = findCamera(root))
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
  std::ofstream f(path);
  if (!f.is_open())
    return false;
  f << serializeToJson(scene);
  return f.good();
}

bool PhSceneSerializer::loadFromFile(PhScene3d &scene, const std::string &path,
                                     PhResourceServer *rs,
                                     PhAssetServer *as) {
  std::ifstream f(path);
  if (!f.is_open())
    return false;
  std::string data((std::istreambuf_iterator<char>(f)),
                   std::istreambuf_iterator<char>());
  return deserializeFromJson(scene, data, rs, as);
}
