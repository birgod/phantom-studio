#include <reflection/PhMeta.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scripting/PhScriptDescription.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <serialization/PhArchive.hpp>

#include <string>

#include <gtest/gtest.h>

namespace {

PhScriptDescription read(const std::string &json,
                         const PhScriptDefaultReader &readDefault = {}) {
  return phReadScriptDescription(PhArchive::fromJson(json), "library",
                                 readDefault);
}

std::string metaOf(const PhScriptProperty &property, std::string_view name) {
  for (const auto &[key, value] : property.metadata)
    if (key == name)
      return value.toString();
  return {};
}

} // namespace

// The library's own enum is not registered yet when a member names it, on the
// first load of all.
TEST(PhScriptDescriptionTest, AMemberMayBeOfAnEnumTheSameLibraryDeclares) {
  const PhScriptDescription described = read(R"({
    "enums": [{"name": "Weather", "values": [{"name": "Rain", "value": 4}]}],
    "classes": [{"name": "Sky", "baseTypeName": "Component3d",
      "description": "Above.", "sourceFile": "sky.rs", "properties": [
        {"name": "now", "type": "Weather", "default": 4,
         "description": "What it is doing."},
        {"name": "past", "type": "list", "default": [4],
         "meta": {"elementType": "Weather"}},
        {"name": "odd", "type": "NoSuchType"}],
      "methods": [], "ports": []}]})");
  ASSERT_EQ(described.enums.size(), 1u);
  EXPECT_EQ(described.enums[0].moduleId, "library");
  ASSERT_EQ(described.classes.size(), 1u);
  EXPECT_EQ(described.classes[0].sourceFile, "sky.rs");
  const PhScriptClass &sky = described.classes[0].declared;
  EXPECT_EQ(sky.description, "Above.");
  ASSERT_EQ(sky.properties.size(), 3u);
  EXPECT_EQ(sky.properties[2].type, nullptr);
  EXPECT_EQ(sky.properties[2].typeName, "NoSuchType")
      << "a class registered after this one is known by its name";
  EXPECT_EQ(sky.properties[0].typeName, "Weather");
  EXPECT_EQ(sky.properties[0].type, PhTypeRegistry::getType<int64_t>());
  EXPECT_EQ(sky.properties[0].defaultValue.toInt64(), 4);
  EXPECT_EQ(metaOf(sky.properties[0], PhMeta::Description.name),
            "What it is doing.");
  EXPECT_EQ(metaOf(sky.properties[1], PhMeta::ElementType.name), "int");
}

TEST(PhScriptDescriptionTest, AMethodKeepsWhatItSaidAndWhatItDidNot) {
  const PhScriptDescription described = read(R"({"enums": [], "classes": [
    {"name": "Sky", "baseTypeName": "Component3d", "properties": [],
     "ports": [], "methods": [
      {"name": "rain", "description": "Pours.", "returns": "void",
       "parameters": [{"name": "on", "type": "Node3d"},
                      {"name": "what", "type": ""},
                      {"name": "drops", "type": "list",
                       "elementType": "double"},
                      {"name": "to", "type": "Node3d", "default": null},
                      {"name": "rate", "type": "double", "default": 2}]},
      {"name": "ask", "returns": ""}]}]})");
  const auto &methods = described.classes.at(0).declared.methods;
  ASSERT_EQ(methods.size(), 2u);
  EXPECT_EQ(methods[0].description, "Pours.");
  EXPECT_TRUE(methods[0].returnsNothing);
  ASSERT_EQ(methods[0].parameters.size(), 5u);
  EXPECT_EQ(methods[0].parameters[0].type, PhTypeRegistry::getType<PhNode3d>());
  EXPECT_FALSE(methods[0].parameters[0].defaultValue.has_value());
  EXPECT_EQ(methods[0].parameters[1].type, nullptr);
  EXPECT_EQ(methods[0].parameters[2].elementType, "double");
  ASSERT_TRUE(methods[0].parameters[3].defaultValue.has_value());
  EXPECT_FALSE(methods[0].parameters[3].defaultValue->isValid());
  EXPECT_DOUBLE_EQ(methods[0].parameters[4].defaultValue->toDouble(), 2.0);
  EXPECT_FALSE(methods[1].returnsNothing);
  EXPECT_EQ(methods[1].returnType, nullptr);
}

// JSON has no word for an engine value, so that one is read off the object the
// class's values came from -- and only that one.
TEST(PhScriptDescriptionTest, AValueJsonCannotCarryIsAskedFor) {
  std::string asked;
  const PhScriptDescription described = read(
      R"({"enums": [], "classes": [{"name": "Sky", "defaults": 7,
        "properties": [{"name": "wind", "type": "Vector3f", "default": null},
                       {"name": "rate", "type": "double", "default": 3}]}]})",
      [&asked](int64_t defaults, const std::string &member) {
        asked += member + std::to_string(defaults);
        return PhVariant(1.0);
      });
  EXPECT_EQ(asked, "wind7");
  const auto &properties = described.classes.at(0).declared.properties;
  ASSERT_EQ(properties.size(), 2u);
  EXPECT_TRUE(properties[0].defaultValue.isValid());
  EXPECT_DOUBLE_EQ(properties[1].defaultValue.toDouble(), 3.0);
}

TEST(PhScriptDescriptionTest, ASignalSaysWhatItCarries) {
  const PhScriptDescription described = read(R"({"enums": [], "classes": [
    {"name": "Sky", "baseTypeName": "Component3d", "properties": [],
     "ports": [], "methods": [], "signals": [
       {"name": "rained", "type": "double", "description": "How much."},
       {"name": "cleared", "type": "void"},
       {"name": "shone", "type": ""},
       {"name": "struck", "type": "Tree"}]}]})");
  ASSERT_EQ(described.classes.size(), 1u);
  const PhScriptClass &sky = described.classes[0].declared;
  ASSERT_EQ(sky.declaredSignals.size(), 4u);
  EXPECT_EQ(sky.declaredSignals[0].type, PhTypeRegistry::getType<double>());
  EXPECT_EQ(sky.declaredSignals[0].description, "How much.");
  EXPECT_TRUE(sky.declaredSignals[1].carriesNothing);
  EXPECT_TRUE(sky.declaredSignals[1].typeName.empty());
  EXPECT_FALSE(sky.declaredSignals[2].carriesNothing) << "not having said";
  EXPECT_EQ(sky.declaredSignals[2].type, nullptr);
  EXPECT_EQ(sky.declaredSignals[3].typeName, "Tree");
}
