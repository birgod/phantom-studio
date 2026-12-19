#include "serialization/PhSerializer.hpp"

#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "math/PhTransform.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhIdRemap.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <chrono>
#include <filesystem>
#include <map>
#include <vector>

#include <gtest/gtest.h>

namespace {

class CountingArchiveNode3d : public PhNode3d {
public:
  inline static int destroyed = 0;

  using PhNode3d::PhNode3d;
  ~CountingArchiveNode3d() override { ++destroyed; }
};

} // namespace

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

struct RefMapHolder {
  std::map<std::string, std::shared_ptr<RefTarget>> byName;
};

PH_REGISTRATION {
  PhType<RefTarget>("RefTarget").constructor<>().property("id", &RefTarget::id);
  PhType<RefHolder>("RefHolder")
      .property("many", &RefHolder::many)
      .meta("refElement", "RefTarget");
  PhType<RefMapHolder>("RefMapHolder")
      .property("byName", &RefMapHolder::byName)
      .meta("refElement", "RefTarget");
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

// A file that says what a property no longer takes leaves it as it was, and
// the rest is read. Read as the first enumerator it would look like a choice.
TEST(PhSerializerTest, AValueThePropertyCannotHoldIsLeftOut) {
  auto *type = PhTypeRegistry::getType<WithEnum>();
  WithEnum object;
  object.color = Color::Blue;
  PhArchive node = PhArchive::object();
  node["color"] = "Mauve";
  ASSERT_TRUE(PhReflectionArchive::load(&object, type, node));
  EXPECT_EQ(object.color, Color::Blue);
  node["color"] = "Green";
  ASSERT_TRUE(PhReflectionArchive::load(&object, type, node));
  EXPECT_EQ(object.color, Color::Green);

  auto *listType = PhTypeRegistry::getType<WithContainers>();
  WithContainers lists;
  PhArchive values = PhArchive::object();
  values["values"] = PhArchive::array({1, "two", 3});
  ASSERT_TRUE(PhReflectionArchive::load(&lists, listType, values));
  EXPECT_EQ(lists.values.size(), 2u);
}

TEST(PhSerializerTest, TypeFieldPresent) {
  Vec3 v{};
  const std::string toml = toToml(v);
  EXPECT_NE(toml.find("__type"), std::string::npos);
  EXPECT_NE(toml.find("Vec3"), std::string::npos);
}

TEST(PhSceneArchiveTest, SkipsNotSerializableNodes) {
  PhScene3d scene;

  auto gridOwned = std::make_unique<PhNode3d>("EditorGrid");
  auto *grid = gridOwned.get();
  grid->setFlag(PhNodeFlag::NotSerializable);
  scene.rootNode()->addChild(std::move(gridOwned));

  auto parentOwned = std::make_unique<PhNode3d>("Parent");
  auto *parent = parentOwned.get();
  auto nestedGridOwned = std::make_unique<PhNode3d>("EditorGrid");
  auto *nestedGrid = nestedGridOwned.get();
  nestedGrid->setFlag(PhNodeFlag::NotSerializable);
  parent->addChild(std::move(nestedGridOwned));
  scene.rootNode()->addChild(std::move(parentOwned));

  const std::string yaml =
      PhScene3dArchive::saveScene(scene).dump(PhArchive::Format::YAML);

  EXPECT_EQ(yaml.find("EditorGrid"), std::string::npos);
  EXPECT_NE(yaml.find("Parent"), std::string::npos);
}

TEST(PhSceneArchiveTest, LoadSceneDeletesExistingRootChildren) {
  CountingArchiveNode3d::destroyed = 0;
  PhScene3d scene;
  scene.rootNode()->addChild(std::make_unique<CountingArchiveNode3d>("Old"));

  PhScene3d emptyScene;
  const PhArchive archive = PhScene3dArchive::saveScene(emptyScene);
  ASSERT_TRUE(PhScene3dArchive::loadScene(scene, archive));

  EXPECT_EQ(CountingArchiveNode3d::destroyed, 1);
  EXPECT_EQ(scene.rootNode()->childCount(), 0u);
}

// Reflection-driven node subtree round-trip: transform, polymorphic component
// reconstruction (via __type), and nested children — no per-type code.
TEST(PhSceneArchiveTest, NodeSubtreeRoundtrip) {
  auto root = std::make_unique<PhNode3d>("Root");
  root->transform().setPosition(PhVector3f(1.f, 2.f, 3.f));

  auto cam = std::make_shared<PhCameraComponent3d>();
  cam->setResolution({1500, 1000});
  cam->setPerspective(50.f, 0.5f, 200.f);
  root->addComponent(cam);

  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  child->setTag("player");
  root->addChild(std::move(childOwned));

  const PhArchive archive = PhScene3dArchive::saveNode(*root);

  auto restored = PhScene3dArchive::createNode(archive);
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->name(), "Root");
  EXPECT_FLOAT_EQ(restored->transform().position().x(), 1.f);
  EXPECT_FLOAT_EQ(restored->transform().position().z(), 3.f);

  auto *restoredCam = restored->getComponent<PhCameraComponent3d>();
  ASSERT_NE(restoredCam, nullptr);
  EXPECT_FLOAT_EQ(restoredCam->fieldOfView(), 50.f);
  EXPECT_EQ(restoredCam->resolution(), PhVector2i(1500, 1000));
  EXPECT_FLOAT_EQ(restoredCam->aspectRatio(), 1.5f);

  ASSERT_EQ(restored->childCount(), 1u);
  EXPECT_EQ(restored->getChild(0)->tag(), "player");
}

// The angles a rotation was typed as are saved with it: 270 opens as 270,
// not as the -90 the rotation alone would read as.
TEST(PhSerializerTest, NodeKeepsItsEulerHint) {
  PhNode3d node("Projector");
  node.transform().setRotation(
      PhQuaternionf(PhVector3f::UnitY(), -PH_HALF_PI_F));
  node.setEulerHint({0.0f, 270.0f, 0.0f});

  auto restored =
      PhScene3dArchive::createNode(PhScene3dArchive::saveNode(node));
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->eulerHint(), PhVector3f(0.0f, 270.0f, 0.0f));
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
    auto sp = std::static_pointer_cast<RefTarget>(v.objectRef());
    return sp ? sp->id : std::string{};
  };
  refs.resolve = [&registry](const std::string &id, PhTypeInfo *) -> PhVariant {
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

// valueEquals must look inside containers (they carry no reflected
// properties): swapping one element makes the lists unequal. This is what lets
// a refList edit (e.g. MeshRenderer.materials) actually apply instead of being
// skipped as "unchanged".
TEST(PhReflectionArchiveTest, AnEmptyRowOfAReferenceListKeepsItsPlace) {
  auto a = std::make_shared<RefTarget>();
  a->id = "first";
  auto b = std::make_shared<RefTarget>();
  b->id = "last";
  std::map<std::string, std::shared_ptr<RefTarget>> registry = {{"first", a},
                                                                {"last", b}};
  PhArchiveRefResolver refs;
  refs.idOf = [](const PhVariant &v) -> std::string {
    auto sp = std::static_pointer_cast<RefTarget>(v.objectRef());
    return sp ? sp->id : std::string{};
  };
  refs.resolve = [&](const std::string &id, PhTypeInfo *) -> PhVariant {
    auto it = registry.find(id);
    return it != registry.end() ? PhVariant(it->second) : PhVariant();
  };

  RefHolder holder;
  holder.many = {nullptr, a, nullptr, b};
  auto *type = PhTypeRegistry::getType<RefHolder>();
  const PhArchive saved = PhReflectionArchive::save(&holder, type, &refs);

  RefHolder loaded;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, type, saved, &refs));
  ASSERT_EQ(loaded.many.size(), 4u);
  EXPECT_EQ(loaded.many[0], nullptr);
  EXPECT_EQ(loaded.many[1], a);
  EXPECT_EQ(loaded.many[2], nullptr);
  EXPECT_EQ(loaded.many[3], b);

  // One whose target has gone is no different: the next is still the next.
  registry.erase("first");
  RefHolder without;
  ASSERT_TRUE(PhReflectionArchive::load(&without, type, saved, &refs));
  ASSERT_EQ(without.many.size(), 4u);
  EXPECT_EQ(without.many[1], nullptr);
  EXPECT_EQ(without.many[3], b);
}

TEST(PhReflectionArchiveTest, ValueEqualsComparesContainerElements) {
  auto a = std::make_shared<RefTarget>();
  a->id = "A";
  auto b = std::make_shared<RefTarget>();
  b->id = "B";

  RefHolder h1;
  h1.many = {a, b};
  RefHolder h2;
  h2.many = {a, a}; // second element swapped
  RefHolder h3;
  h3.many = {a, b}; // same elements as h1

  auto *ti = PhTypeRegistry::getType<RefHolder>();
  auto *prop = ti->findProperty("many");
  auto val = [&](RefHolder &h) { return prop->getValue(&h); };

  EXPECT_FALSE(PhReflectionArchive::valueEquals(val(h1), val(h2)));
  EXPECT_TRUE(PhReflectionArchive::valueEquals(val(h1), val(h3)));
}

// Associative container-of-references serializes as a {key: id} object and
// reconnects through the resolver — the primitive behind named texture tables
// like PhShaderMaterial3dResource.textures.
TEST(PhReflectionArchiveTest, ReferenceAssociativeContainerRoundtrip) {
  auto a = std::make_shared<RefTarget>();
  a->id = "texA";
  auto b = std::make_shared<RefTarget>();
  b->id = "texB";

  std::map<std::string, std::shared_ptr<RefTarget>> registry = {{"texA", a},
                                                                {"texB", b}};
  PhArchiveRefResolver refs;
  refs.idOf = [](const PhVariant &v) -> std::string {
    auto sp = std::static_pointer_cast<RefTarget>(v.objectRef());
    return sp ? sp->id : std::string{};
  };
  refs.resolve = [&registry](const std::string &id, PhTypeInfo *) -> PhVariant {
    auto it = registry.find(id);
    return it != registry.end() ? PhVariant(it->second) : PhVariant();
  };

  RefMapHolder src;
  src.byName = {{"albedo", a}, {"normal", b}};

  auto *ti = PhTypeRegistry::getType<RefMapHolder>();
  PhArchive node = PhReflectionArchive::save(&src, ti, &refs);

  // Stored as {key: id}, not inlined objects.
  const std::string json = node.dump(PhArchive::Format::JSON);
  EXPECT_NE(json.find("albedo"), std::string::npos);
  EXPECT_NE(json.find("texA"), std::string::npos);
  EXPECT_EQ(json.find("\"id\""), std::string::npos);

  RefMapHolder dst;
  ASSERT_TRUE(PhReflectionArchive::load(&dst, ti, node, &refs));
  ASSERT_EQ(dst.byName.size(), 2u);
  ASSERT_EQ(dst.byName.count("albedo"), 1u);
  ASSERT_EQ(dst.byName.count("normal"), 1u);
  EXPECT_EQ(dst.byName["albedo"]->id, "texA");
  EXPECT_EQ(dst.byName["normal"]->id, "texB");
}

// PhAsset metadata now flows through the unified serializer (reflection-based).
TEST(PhAssetTest, ReflectionRoundtrip) {
  PhAsset src;
  src.id = "abc123";
  src.typeName = "ImageTextureResource";
  src.mode = PhAssetMode::Reference;
  src.source = "assets://tex.png";
  src.originalName = "tex.png";

  auto *ti = PhTypeRegistry::getType<PhAsset>();
  ASSERT_NE(ti, nullptr);
  const std::string toml =
      PhSerializer::serializeToString(&src, ti, PhSerializer::Format::TOML);

  PhAsset dst;
  ASSERT_TRUE(PhSerializer::deserializeFromString(&dst, ti, toml,
                                                  PhSerializer::Format::TOML));
  EXPECT_EQ(dst.id, "abc123");
  EXPECT_EQ(dst.typeName, "ImageTextureResource");
  EXPECT_EQ(dst.mode, PhAssetMode::Reference);
  EXPECT_EQ(dst.source, "assets://tex.png");
  EXPECT_EQ(dst.originalName, "tex.png");
}

TEST(PhAssetTest, LegacyResourceTypeLoadsAsResourceSuffixedType) {
  namespace fs = std::filesystem;
  const auto nonce =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path dir =
      fs::temp_directory_path() /
      ("PhAssetTest_LegacyResourceType_" + std::to_string(nonce));
  ASSERT_TRUE(fs::create_directories(dir));

  const fs::path assetPath = dir / "legacy.asset";
  PhAsset asset;
  asset.id = "legacy-id";
  // The legacy short form, which the loader completes with the Resource
  // suffix. Unprefixed now, like every reflected name.
  asset.typeName = "ImageTexture";
  asset.mode = PhAssetMode::Reference;
  asset.source = "assets://legacy.png";
  asset.originalName = "legacy.png";
  ASSERT_TRUE(asset.save(assetPath.string()));

  PhAssetServer server;
  ASSERT_TRUE(server.loadAsset(assetPath.string()));
  const PhAsset *loaded = server.findByPath(assetPath.string());
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->typeName, "ImageTextureResource");

  fs::remove_all(dir);
}

// Extension -> resource type is derived from type_meta("extensions"), not a
// hardcoded table.
TEST(PhAssetTest, ExtensionTypeFromReflectionMeta) {
  EXPECT_EQ(PhAssetServer::typeForExtension("png"), "ImageTextureResource");
  EXPECT_EQ(PhAssetServer::typeForExtension("jpg"), "ImageTextureResource");
  EXPECT_EQ(PhAssetServer::typeForExtension("glb"), "SceneContainer3dResource");
  EXPECT_EQ(PhAssetServer::typeForExtension("obj"), "SceneContainer3dResource");
  // An unknown extension has no reflected type; the file still imports.
  EXPECT_TRUE(PhAssetServer::typeForExtension("xyz").empty());
  // A leading dot is tolerated so callers can pass path.extension() directly.
  EXPECT_EQ(PhAssetServer::typeForExtension(".PNG"), "ImageTextureResource");
}

// A container publishes its subresources into the ResourceServer under stable
// global ids; instantiating it yields a node graph whose MeshRenderer holds
// those resources as ordinary references that serialize back to the ids.
TEST(PhSceneArchiveTest, ContainerPublishAndInstantiate) {
  PhResourceServer rs;
  rs.initialize();

  auto container = std::make_shared<PhSceneContainer3dResource>();
  container->setId("owner123");
  container->addMesh("m0", "mesh0", std::make_shared<PhMesh3dResource>());
  container->addMaterial("mat0", "material0",
                         std::make_shared<PhPbrMaterial3dResource>());
  container->addPrimitive({"p0", "m0", "mat0"});

  container->publishInto(rs);

  // Subresources are first-class, resolvable by stable global ids.
  auto mesh = rs.findById("owner123#mesh:m0");
  auto mat = rs.findById("owner123#mat:mat0");
  ASSERT_TRUE(mesh);
  ASSERT_TRUE(mat);
  EXPECT_EQ(mesh->id(), "owner123#mesh:m0");
  EXPECT_EQ(mat->id(), "owner123#mat:mat0");

  // Instantiation references those published resources; saving emits the ids.
  auto node = PhScene3dArchive::instantiateContainer(*container);
  ASSERT_TRUE(node);
  const std::string json =
      PhScene3dArchive::saveNode(*node).dump(PhArchive::Format::JSON);
  EXPECT_NE(json.find("owner123#mesh:m0"), std::string::npos);
  EXPECT_NE(json.find("owner123#mat:mat0"), std::string::npos);

  rs.finalize();
}

// Freshening rewrites the archive's own ids and every reference to them, while
// references leaving the archive keep pointing at their original target.
TEST(PhIdRemapTest, RewiresInternalRefsAndKeepsExternalOnes) {
  PhArchive root = PhArchive::object();
  root["id"] = PhArchive(std::string("root-id"));
  PhArchive children = PhArchive::array();
  PhArchive child = PhArchive::object();
  child["id"] = PhArchive(std::string("child-id"));
  // A ref to a sibling inside the archive, and one to a resource outside it.
  child["connectedBody"] = PhArchive(std::string("root-id"));
  child["texture"] = PhArchive(std::string("outside-id"));
  children.push(std::move(child));
  root["children"] = std::move(children);

  PhArchive fresh = root;
  PhIdRemap::freshen(fresh);

  const std::string newRootId = fresh["id"].asString();
  PhArchive &newChild = fresh["children"].elements()[0];
  EXPECT_NE(newRootId, "root-id");
  EXPECT_NE(newChild["id"].asString(), "child-id");
  EXPECT_EQ(newChild["connectedBody"].asString(), newRootId);
  EXPECT_EQ(newChild["texture"].asString(), "outside-id");
}

// A node subtree round-trips through a .prefab file on disk.
TEST(PhSceneArchiveTest, PrefabFileRoundtrip) {
  auto root = std::make_unique<PhNode3d>("Prefab");
  root->transform().setPosition(PhVector3f(3.f, 0.f, 0.f));
  root->addComponent(std::make_shared<PhCameraComponent3d>());
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  child->setTag("leaf");
  root->addChild(std::move(childOwned));

  const std::string path = "/tmp/ph_test_prefab.prefab";
  ASSERT_TRUE(PhScene3dArchive::savePrefab(*root, path));

  auto loaded = PhScene3dArchive::instantiatePrefab(path);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->name(), "Prefab");
  EXPECT_FLOAT_EQ(loaded->transform().position().x(), 3.f);
  ASSERT_NE(loaded->getComponent<PhCameraComponent3d>(), nullptr);
  ASSERT_EQ(loaded->childCount(), 1u);
  EXPECT_EQ(loaded->getChild(0)->tag(), "leaf");

  // Instantiating is id-fresh, so the same prefab can be dropped repeatedly
  // into the scene that already holds the original.
  auto second = PhScene3dArchive::instantiatePrefab(path);
  ASSERT_NE(second, nullptr);
  EXPECT_NE(loaded->id(), root->id());
  EXPECT_NE(loaded->id(), second->id());
  EXPECT_NE(loaded->getChild(0)->id(), second->getChild(0)->id());
}

// The same archive serializes identically through any backend format.
TEST(PhSceneArchiveTest, FormatNeutralRoundtrip) {
  auto node = std::make_unique<PhNode3d>("Fmt");
  node->transform().setPosition(PhVector3f(7.f, 0.f, 0.f));
  const PhArchive archive = PhScene3dArchive::saveNode(*node);

  for (auto fmt : {PhArchive::Format::TOML, PhArchive::Format::JSON,
                   PhArchive::Format::YAML}) {
    bool ok = false;
    PhArchive reparsed = PhArchive::parse(archive.dump(fmt), fmt, &ok);
    ASSERT_TRUE(ok);
    auto restored = PhScene3dArchive::createNode(reparsed);
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->name(), "Fmt");
    EXPECT_FLOAT_EQ(restored->transform().position().x(), 7.f);
  }
}

// Every project file carries the format it was written in, so a later
// version can tell an old file from a new one.
TEST(PhArchiveFileTest, AFileSaysWhichFormatItWasWrittenIn) {
  const auto path =
      std::filesystem::temp_directory_path() / "PhArchiveFileTest_written.toml";
  PhArchive document = PhArchive::object();
  document["name"] = "Stage";
  document[PhArchiveFile::VersionKey] = int64_t(0); // a stale copy is replaced
  ASSERT_TRUE(PhArchiveFile::write(path.string(), std::move(document),
                                   PhArchive::Format::TOML));

  const auto read = PhArchiveFile::read(path.string(), PhArchive::Format::TOML);
  ASSERT_TRUE(read);
  ASSERT_NE(read->find(PhArchiveFile::VersionKey), nullptr);
  EXPECT_EQ(read->find(PhArchiveFile::VersionKey)->asInt(),
            PhArchiveFile::FormatVersion);
  EXPECT_EQ(read->find("name")->asString(), "Stage");
  std::filesystem::remove(path);
}

// A file from before 0.1 has no version, and one from a newer engine has a
// higher one. Both are read: the first is simply old, and the second is the
// user's work, which a warning serves better than a refusal.
TEST(PhArchiveFileTest, OlderAndNewerFilesAreStillRead) {
  const auto path =
      std::filesystem::temp_directory_path() / "PhArchiveFileTest_read.toml";
  for (const std::string text :
       {std::string("name = 'Old'\n"),
        "formatVersion = " + std::to_string(PhArchiveFile::FormatVersion + 1) +
            "\nname = 'Old'\n"}) {
    {
      PhFile file(path.string());
      ASSERT_TRUE(
          file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text));
      ASSERT_TRUE(file.write(text));
    }
    const auto read =
        PhArchiveFile::read(path.string(), PhArchive::Format::TOML);
    ASSERT_TRUE(read) << text;
    EXPECT_EQ(read->find("name")->asString(), "Old") << text;
  }
  std::filesystem::remove(path);
  EXPECT_FALSE(PhArchiveFile::read(path.string(), PhArchive::Format::TOML));
}
