#include "PhScene2dSerializer.hpp"
#include "PhAssetServer.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhImage.hpp"
#include "PhImageTexture.hpp"
#include "PhNode2d.hpp"
#include "PhResourceServer.hpp"
#include "PhScene2d.hpp"
#include "PhSpriteRendererComponent2d.hpp"
#include "PhTexture.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVector.hpp"
#include <yaml-cpp/yaml.h>

namespace {

YAML::Node colorToYaml(const PhColor &c) {
  YAML::Node n;
  n.push_back(c.r);
  n.push_back(c.g);
  n.push_back(c.b);
  n.push_back(c.a);
  return n;
}

PhColor yamlToColor(const YAML::Node &n) {
  if (!n.IsSequence() || n.size() < 4)
    return PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  return PhColor(n[0].as<float>(), n[1].as<float>(), n[2].as<float>(),
                 n[3].as<float>());
}

YAML::Node vec2ToYaml(const PhVector2f &v) {
  YAML::Node n;
  n.push_back(v.x());
  n.push_back(v.y());
  return n;
}

PhVector2f yamlToVec2(const YAML::Node &n) {
  if (!n.IsSequence() || n.size() < 2)
    return PhVector2f::Zero();
  return PhVector2f(n[0].as<float>(), n[1].as<float>());
}

YAML::Node serializeComponent2d(const PhComponent2d *comp) {
  YAML::Node n;
  n["enabled"] = comp->isEnabled();

  if (const auto *sprite =
          dynamic_cast<const PhSpriteRendererComponent2d *>(comp)) {
    n["type"] = "PhSpriteRendererComponent2d";
    n["texture_asset_path"] = sprite->getTextureAssetPath();
    const PhColor tint = sprite->getTint();
    n["tint"] = colorToYaml(tint);
    n["flip_h"] = sprite->isFlipHorizontal();
    n["flip_v"] = sprite->isFlipVertical();
  } else {
    n["type"] = "Unknown";
  }
  return n;
}

std::shared_ptr<PhComponent2d> deserializeComponent2d(const YAML::Node &n,
                                                      PhAssetServer *as) {
  const std::string type = n["type"] ? n["type"].as<std::string>() : "";

  if (type == "PhSpriteRendererComponent2d") {
    auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
    sprite->setEnabled(n["enabled"] ? n["enabled"].as<bool>() : true);

    if (n["tint"])
      sprite->setTint(yamlToColor(n["tint"]));
    if (n["flip_h"])
      sprite->setFlipHorizontal(n["flip_h"].as<bool>());
    if (n["flip_v"])
      sprite->setFlipVertical(n["flip_v"].as<bool>());

    std::string assetPath = n["texture_asset_path"]
                                ? n["texture_asset_path"].as<std::string>()
                                : "";
    if (!assetPath.empty() && as) {
      sprite->setTextureAssetPath(assetPath);
      const PhAsset *asset = as->getByPath(assetPath);
      if (asset) {
        auto *baseTexType = PhTypeRegistry::getType<PhTexture>();
        auto *assetTypeInfo = PhTypeRegistry::getTypeByName(asset->typeName);
        if (assetTypeInfo && baseTexType &&
            assetTypeInfo->isDerivedFrom(baseTexType)) {
          auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
          if (rs && as->openAsset(assetPath, rs)) {
            auto texture =
                std::dynamic_pointer_cast<PhTexture>(rs->getById(asset->id));
            if (texture)
              sprite->setOwnedTexture(texture);
          }
        } else {
          std::string sourcePath = PhAssetServer::resolveSource(*asset);
          auto image = std::make_shared<PhImage>();
          if (image->load(sourcePath.c_str()) && image->isValid()) {
            auto texture = std::make_shared<PhImageTexture>();
            texture->setImage(image);
            sprite->setOwnedTexture(texture);
          }
        }
      }
    }
    return sprite;
  }

  return nullptr;
}

bool shouldSerializeNode(const PhNode2d *node) {
  return node && !node->hasFlag(PhNode2dFlag::NotSerializable);
}

YAML::Node serializeNode2d(const PhNode2d *node) {
  YAML::Node n;
  n["name"] = node->getName();
  n["active"] = node->isActive();
  n["tag"] = node->getTag();
  if (node->getFlags() != 0)
    n["flags"] = node->getFlags();

  n["position"] = vec2ToYaml(node->position());
  n["rotation"] = node->rotation();
  n["scale"] = vec2ToYaml(node->scale());
  n["size"] = vec2ToYaml(node->size());
  n["pivot"] = vec2ToYaml(node->pivot());
  n["opacity"] = node->opacity();
  n["z_order"] = node->zOrder();

  YAML::Node comps(YAML::NodeType::Sequence);
  for (auto *comp : node->getAllComponents())
    comps.push_back(serializeComponent2d(comp));
  n["components"] = comps;

  YAML::Node children(YAML::NodeType::Sequence);
  for (size_t i = 0; i < node->getChildCount(); ++i) {
    auto *child = node->getChild(i);
    if (shouldSerializeNode(child))
      children.push_back(serializeNode2d(child));
  }
  n["children"] = children;

  return n;
}

PhNode2d *deserializeNode2d(const YAML::Node &n, PhAssetServer *as) {
  auto *node = new PhNode2d(n["name"] ? n["name"].as<std::string>() : "Node2d");
  node->setActive(n["active"] ? n["active"].as<bool>() : true);
  node->setTag(n["tag"] ? n["tag"].as<std::string>() : "");
  node->setFlags(n["flags"] ? n["flags"].as<uint32_t>() : 0u);

  if (n["position"])
    node->setPosition(yamlToVec2(n["position"]));
  if (n["rotation"])
    node->setRotation(n["rotation"].as<float>());
  if (n["scale"])
    node->setScale(yamlToVec2(n["scale"]));
  if (n["size"])
    node->setSize(yamlToVec2(n["size"]));
  if (n["pivot"])
    node->setPivot(yamlToVec2(n["pivot"]));
  if (n["opacity"])
    node->setOpacity(n["opacity"].as<float>());
  if (n["z_order"])
    node->setZOrder(n["z_order"].as<int>());

  if (n["components"] && n["components"].IsSequence()) {
    for (const auto &c : n["components"]) {
      auto comp = deserializeComponent2d(c, as);
      if (comp)
        node->addComponent(comp);
    }
  }

  if (n["children"] && n["children"].IsSequence()) {
    for (const auto &ch : n["children"]) {
      auto *child = deserializeNode2d(ch, as);
      if (child)
        node->addChild(child);
    }
  }

  return node;
}

} // namespace

std::string PhScene2dSerializer::serializeToYaml(const PhScene2d &scene) {
  YAML::Node root;
  root["name"] = scene.getName();
  root["clear_color"] = colorToYaml(scene.getClearColor());
  root["canvas_width"] = scene.getCanvasWidth();
  root["canvas_height"] = scene.getCanvasHeight();

  YAML::Node nodes(YAML::NodeType::Sequence);
  const auto *rootNode = scene.getRootNode();
  for (size_t i = 0; i < rootNode->getChildCount(); ++i) {
    auto *node = rootNode->getChild(i);
    if (shouldSerializeNode(node))
      nodes.push_back(serializeNode2d(node));
  }
  root["nodes"] = nodes;

  return YAML::Dump(root);
}

bool PhScene2dSerializer::deserializeFromYaml(PhScene2d &scene,
                                              const std::string &yaml,
                                              PhAssetServer *as) {
  try {
    YAML::Node root = YAML::Load(yaml);

    scene.setName(root["name"] ? root["name"].as<std::string>() : "Scene2d");
    if (root["clear_color"])
      scene.setClearColor(yamlToColor(root["clear_color"]));
    if (root["canvas_width"] && root["canvas_height"])
      scene.setCanvasSize(root["canvas_width"].as<int>(),
                          root["canvas_height"].as<int>());

    auto *rootNode = scene.getRootNode();
    while (rootNode->getChildCount() > 0)
      rootNode->removeChild(rootNode->getChild(0));

    if (root["nodes"] && root["nodes"].IsSequence()) {
      for (const auto &n : root["nodes"]) {
        auto *node = deserializeNode2d(n, as);
        if (node)
          rootNode->addChild(node);
      }
    }

    return true;
  } catch (const std::exception &) {
    return false;
  }
}

bool PhScene2dSerializer::saveToFile(const PhScene2d &scene,
                                     const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(serializeToYaml(scene));
}

bool PhScene2dSerializer::loadFromFile(PhScene2d &scene,
                                       const std::string &path,
                                       PhAssetServer *as) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return false;
  return deserializeFromYaml(scene, file.readAll(), as);
}
