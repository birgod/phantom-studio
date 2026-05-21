#include "PhSerializer.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhScene3d.hpp"
#include "PhSceneSerializer.hpp"
#include "PhTypeRegistry.hpp"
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

TEST(PhSceneSerializerTest, SkipsNotSerializableNodes) {
  PhScene3d scene;

  auto *grid = new PhNode3d("EditorGrid");
  grid->setFlag(PhNodeFlag::NotSerializable);
  scene.getRootNode()->addChild(grid);

  auto *parent = new PhNode3d("Parent");
  auto *nestedGrid = new PhNode3d("EditorGrid");
  nestedGrid->setFlag(PhNodeFlag::NotSerializable);
  parent->addChild(nestedGrid);
  scene.getRootNode()->addChild(parent);

  const std::string yaml = PhSceneSerializer::serializeToYaml(scene);

  EXPECT_EQ(yaml.find("EditorGrid"), std::string::npos);
  EXPECT_NE(yaml.find("Parent"), std::string::npos);
}
