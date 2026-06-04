#include "PhArchive.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhMesh3d.hpp"
#include "PhPbrMaterial3d.hpp"
#include "PhSceneContainer3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include "PhSerializer.hpp"
#include "PhTransform.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>
#include <map>
#include <vector>

// ============================================================================
// Test types
// ============================================================================

struct Vec3 {
  float x = 0.f, y = 0.f, z = 0.f;
};

PH_REGISTRATION {
  PhType<Vec3>("Vec3")
      .property("x", &Vec3::x)
      .property("y", &Vec3::y)
      .property("z", &Vec3::z);
};

struct Transform {
  Vec3 position;
  Vec3 scale{1.f, 1.f, 1.f};
  std::string name;
};

PH_REGISTRATION {
  PhType<Transform>("Transform")
      .property("name", &Transform::name)
      .property("position", &Transform::position)
      .property("scale", &Transform::scale);
};

struct WithContainers {
  std::vector<float> values;
  std::map<std::string, float> params;
};

PH_REGISTRATION {
  PhType<WithContainers>("WithContainers")
      .property("values", &WithContainers::values)
      .property("params", &WithContainers::params);
};

// Referenceable target + a holder with a container-of-references property.
struct RefTarget {
  std::string id;
};

struct RefHolder {
  std::vector<std::shared_ptr<RefTarget>> many;
};

PH_REGISTRATION {
  PhType<RefTarget>("RefTarget").constructor<>().property("id", &RefTarget::id);
  PhType<RefHolder>("RefHolder")
      .property("many", &RefHolder::many)
      .property_meta("refElement", "RefTarget");
}

enum class Color : int32_t { Red = 0, Green = 1, Blue = 2 };

struct WithEnum {
  Color color = Color::Red;
};

PH_REGISTRATION {
  PhType<WithEnum>("WithEnum").property("color", &WithEnum::color);
  PhEnum<Color>("Color")
      .value("Red", Color::Red)
      .value("Green", Color::Green)
      .value("Blue", Color::Blue);
};

// ============================================================================
// Helpers
// ============================================================================

template <typename T> static std::string toToml(T &obj) {
  auto *ti = PhTypeRegistry::getType<T>();
  return PhSerializer::serializeToString(&obj, ti, PhSerializer::Format::TOML);
}

template <typename T> static std::string toJson(T &obj) {
  auto *ti = PhTypeRegistry::getType<T>();
  return PhSerializer::serializeToString(&obj, ti, PhSerializer::Format::JSON);
}

template <typename T> static bool fromToml(T &obj, const std::string &data) {
  auto *ti = PhTypeRegistry::getType<T>();
  return PhSerializer::deserializeFromString(&obj, ti, data,
                                             PhSerializer::Format::TOML);
}

template <typename T> static bool fromJson(T &obj, const std::string &data) {
  auto *ti = PhTypeRegistry::getType<T>();
  return PhSerializer::deserializeFromString(&obj, ti, data,
                                             PhSerializer::Format::JSON);
}

// ============================================================================
// Tests: basic scalar roundtrip
// ============================================================================

TEST(PhSerializerTest, TomlScalarRoundtrip) {
  Vec3 src{1.f, 2.f, 3.f};
  const std::string toml = toToml(src);

  Vec3 dst{};
  ASSERT_TRUE(fromToml(dst, toml));
  EXPECT_FLOAT_EQ(dst.x, 1.f);
  EXPECT_FLOAT_EQ(dst.y, 2.f);
  EXPECT_FLOAT_EQ(dst.z, 3.f);
}

TEST(PhSerializerTest, JsonScalarRoundtrip) {
  Vec3 src{4.f, 5.f, 6.f};
  const std::string json = toJson(src);

  Vec3 dst{};
  ASSERT_TRUE(fromJson(dst, json));
  EXPECT_FLOAT_EQ(dst.x, 4.f);
  EXPECT_FLOAT_EQ(dst.y, 5.f);
  EXPECT_FLOAT_EQ(dst.z, 6.f);
}

// ============================================================================
// Tests: nested object roundtrip
// ============================================================================

TEST(PhSerializerTest, TomlNestedObjectRoundtrip) {
  Transform src;
  src.name = "root";
  src.position = {1.f, 2.f, 3.f};
  src.scale = {2.f, 2.f, 2.f};

  const std::string toml = toToml(src);

  Transform dst;
  ASSERT_TRUE(fromToml(dst, toml));
  EXPECT_EQ(dst.name, "root");
  EXPECT_FLOAT_EQ(dst.position.x, 1.f);
  EXPECT_FLOAT_EQ(dst.scale.x, 2.f);
}

TEST(PhSerializerTest, JsonNestedObjectRoundtrip) {
  Transform src;
  src.name = "node";
  src.position = {-1.f, 0.f, 5.f};

  const std::string json = toJson(src);

  Transform dst;
  ASSERT_TRUE(fromJson(dst, json));
  EXPECT_EQ(dst.name, "node");
  EXPECT_FLOAT_EQ(dst.position.x, -1.f);
  EXPECT_FLOAT_EQ(dst.position.z, 5.f);
}

// ============================================================================
// Tests: container roundtrip
// ============================================================================

TEST(PhSerializerTest, TomlSequentialContainerRoundtrip) {
  WithContainers src;
  src.values = {1.f, 2.f, 3.f};

  const std::string toml = toToml(src);

  WithContainers dst;
  ASSERT_TRUE(fromToml(dst, toml));
  ASSERT_EQ(dst.values.size(), 3u);
  EXPECT_FLOAT_EQ(dst.values[0], 1.f);
  EXPECT_FLOAT_EQ(dst.values[2], 3.f);
}

TEST(PhSerializerTest, TomlAssociativeContainerRoundtrip) {
  WithContainers src;
  src.params = {{"alpha", 0.5f}, {"beta", 1.0f}};

  const std::string toml = toToml(src);

  WithContainers dst;
  ASSERT_TRUE(fromToml(dst, toml));
  ASSERT_TRUE(dst.params.count("alpha"));
  EXPECT_FLOAT_EQ(dst.params["alpha"], 0.5f);
  EXPECT_FLOAT_EQ(dst.params["beta"], 1.0f);
}

// ============================================================================
// Tests: enum roundtrip
// ============================================================================

TEST(PhSerializerTest, TomlEnumRoundtrip) {
  WithEnum src;
  src.color = Color::Blue;

  const std::string toml = toToml(src);
  // Enum should be serialized as a string
  EXPECT_NE(toml.find("Blue"), std::string::npos);

  WithEnum dst;
  ASSERT_TRUE(fromToml(dst, toml));
  EXPECT_EQ(dst.color, Color::Blue);
}

// ============================================================================
// Tests: __type field
// ============================================================================

TEST(PhSerializerTest, TypeFieldPresent) {
  Vec3 v{};
  const std::string toml = toToml(v);
  EXPECT_NE(toml.find("__type"), std::string::npos);
  EXPECT_NE(toml.find("Vec3"), std::string::npos);
}

TEST(PhSceneArchiveTest, SkipsNotSerializableNodes) {
  PhScene3d scene;

  auto *grid = new PhNode3d("EditorGrid");
  grid->setFlag(PhNodeFlag::NotSerializable);
  scene.getRootNode()->addChild(grid);

  auto *parent = new PhNode3d("Parent");
  auto *nestedGrid = new PhNode3d("EditorGrid");
  nestedGrid->setFlag(PhNodeFlag::NotSerializable);
  parent->addChild(nestedGrid);
  scene.getRootNode()->addChild(parent);

  const std::string yaml =
      PhScene3dArchive::saveScene(scene).dump(PhArchive::Format::YAML);

  EXPECT_EQ(yaml.find("EditorGrid"), std::string::npos);
  EXPECT_NE(yaml.find("Parent"), std::string::npos);
}

// Reflection-driven node subtree round-trip: transform, polymorphic component
// reconstruction (via __type), and nested children — no per-type code.
TEST(PhSceneArchiveTest, NodeSubtreeRoundtrip) {
  auto *root = new PhNode3d("Root");
  root->transform().setPosition(PhVector3f(1.f, 2.f, 3.f));

  auto cam = std::make_shared<PhCameraComponent3d>();
  cam->setPerspective(50.f, 1.5f, 0.5f, 200.f);
  root->addComponent(cam);

  auto *child = new PhNode3d("Child");
  child->setTag("player");
  root->addChild(child);

  const PhArchive archive = PhScene3dArchive::saveNode(*root);

  PhNode3d *restored = PhScene3dArchive::createNode(archive);
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->getName(), "Root");
  EXPECT_FLOAT_EQ(restored->transform().position().x(), 1.f);
  EXPECT_FLOAT_EQ(restored->transform().position().z(), 3.f);

  auto *restoredCam = restored->getComponent<PhCameraComponent3d>();
  ASSERT_NE(restoredCam, nullptr);
  EXPECT_FLOAT_EQ(restoredCam->getFieldOfView(), 50.f);

  ASSERT_EQ(restored->getChildCount(), 1u);
  EXPECT_EQ(restored->getChild(0)->getTag(), "player");

  delete root;
  delete restored;
}

// Container-of-references serializes as an array of id strings and reconnects
// through the resolver — the primitive behind MeshRenderer.materials etc.
TEST(PhReflectionArchiveTest, ReferenceContainerRoundtrip) {
  auto a = std::make_shared<RefTarget>();
  a->id = "matA";
  auto b = std::make_shared<RefTarget>();
  b->id = "matB";

  std::map<std::string, std::shared_ptr<RefTarget>> registry = {{"matA", a},
                                                                {"matB", b}};
  PhArchiveRefResolver refs;
  refs.idOf = [](const PhVariant &v) -> std::string {
    auto sp = std::static_pointer_cast<RefTarget>(v.getObjectRef());
    return sp ? sp->id : std::string{};
  };
  refs.resolve = [&registry](const std::string &id,
                             PhTypeInfo *) -> PhVariant {
    auto it = registry.find(id);
    return it != registry.end() ? PhVariant(it->second) : PhVariant();
  };

  RefHolder src;
  src.many = {a, b};

  auto *ti = PhTypeRegistry::getType<RefHolder>();
  PhArchive node = PhReflectionArchive::save(&src, ti, &refs);

  // Stored as ids, not inlined objects.
  const std::string json = node.dump(PhArchive::Format::JSON);
  EXPECT_NE(json.find("matA"), std::string::npos);
  EXPECT_EQ(json.find("\"id\""), std::string::npos);

  RefHolder dst;
  ASSERT_TRUE(PhReflectionArchive::load(&dst, ti, node, &refs));
  ASSERT_EQ(dst.many.size(), 2u);
  EXPECT_EQ(dst.many[0]->id, "matA");
  EXPECT_EQ(dst.many[1]->id, "matB");
}

// PhAsset metadata now flows through the unified serializer (reflection-based).
TEST(PhAssetTest, ReflectionRoundtrip) {
  PhAsset src;
  src.id = "abc123";
  src.typeName = "PhImageTexture";
  src.mode = "reference";
  src.source = "assets://tex.png";
  src.originalName = "tex.png";

  auto *ti = PhTypeRegistry::getType<PhAsset>();
  ASSERT_NE(ti, nullptr);
  const std::string toml =
      PhSerializer::serializeToString(&src, ti, PhSerializer::Format::TOML);

  PhAsset dst;
  ASSERT_TRUE(PhSerializer::deserializeFromString(
      &dst, ti, toml, PhSerializer::Format::TOML));
  EXPECT_EQ(dst.id, "abc123");
  EXPECT_EQ(dst.typeName, "PhImageTexture");
  EXPECT_EQ(dst.mode, "reference");
  EXPECT_EQ(dst.source, "assets://tex.png");
  EXPECT_EQ(dst.originalName, "tex.png");
}

// Extension -> resource type is derived from type_meta("extensions"), not a
// hardcoded table.
TEST(PhAssetTest, ExtensionTypeFromReflectionMeta) {
  EXPECT_EQ(PhAssetServer::typeForExtension("png"), "PhImageTexture");
  EXPECT_EQ(PhAssetServer::typeForExtension("jpg"), "PhImageTexture");
  EXPECT_EQ(PhAssetServer::typeForExtension("glb"), "PhSceneContainer3d");
  EXPECT_EQ(PhAssetServer::typeForExtension("obj"), "PhSceneContainer3d");
  EXPECT_EQ(PhAssetServer::typeForExtension("xyz"), "file");
}

// An imported container bakes into a prefab node whose MeshRenderer references
// the container's sub-assets by id (Unity-style imported model = prefab).
TEST(PhSceneArchiveTest, BakeContainerToPrefab) {
  PhSceneContainer3d container;
  container.addMesh("m0", "mesh0", std::make_shared<PhMesh3d>());
  container.addMaterial("mat0", "material0",
                        std::make_shared<PhPbrMaterial3d>());
  container.addPrimitive({"p0", "m0", "mat0"});

  const PhArchive prefab =
      PhScene3dArchive::bakeContainer(container, "owner123");
  const std::string json = prefab.dump(PhArchive::Format::JSON);

  EXPECT_NE(json.find("PhMeshRendererComponent3d"), std::string::npos);
  EXPECT_NE(json.find("owner123#mesh"), std::string::npos);
  EXPECT_NE(json.find("owner123#mat:mat0"), std::string::npos);
}

// A node subtree round-trips through a .prefab file on disk.
TEST(PhSceneArchiveTest, PrefabFileRoundtrip) {
  auto *root = new PhNode3d("Prefab");
  root->transform().setPosition(PhVector3f(3.f, 0.f, 0.f));
  root->addComponent(std::make_shared<PhCameraComponent3d>());
  auto *child = new PhNode3d("Child");
  child->setTag("leaf");
  root->addChild(child);

  const std::string path = "/tmp/ph_test_prefab.prefab";
  ASSERT_TRUE(PhScene3dArchive::savePrefab(*root, path));

  PhNode3d *loaded = PhScene3dArchive::loadPrefab(path);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->getName(), "Prefab");
  EXPECT_FLOAT_EQ(loaded->transform().position().x(), 3.f);
  ASSERT_NE(loaded->getComponent<PhCameraComponent3d>(), nullptr);
  ASSERT_EQ(loaded->getChildCount(), 1u);
  EXPECT_EQ(loaded->getChild(0)->getTag(), "leaf");

  delete root;
  delete loaded;
}

// The same archive serializes identically through any backend format.
TEST(PhSceneArchiveTest, FormatNeutralRoundtrip) {
  auto *node = new PhNode3d("Fmt");
  node->transform().setPosition(PhVector3f(7.f, 0.f, 0.f));
  const PhArchive archive = PhScene3dArchive::saveNode(*node);

  for (auto fmt : {PhArchive::Format::TOML, PhArchive::Format::JSON,
                   PhArchive::Format::YAML}) {
    bool ok = false;
    PhArchive reparsed = PhArchive::parse(archive.dump(fmt), fmt, &ok);
    ASSERT_TRUE(ok);
    PhNode3d *restored = PhScene3dArchive::createNode(reparsed);
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->getName(), "Fmt");
    EXPECT_FLOAT_EQ(restored->transform().position().x(), 7.f);
    delete restored;
  }
  delete node;
}
