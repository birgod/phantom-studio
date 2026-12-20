// Settings through the generic tools. A section is still not a PhObject and is
// in no registry, so it is reached only by naming it -- { settings: <section> }
// -- but what happens then is the same value layer as everything else: enums by
// name, a secret masked, a write refused.

#include "PhEngine.hpp"
#include "ai/PhToolCatalog.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <string>

#include <gtest/gtest.h>

using Json = PhToolCatalog::Json;

namespace {

class ToolTestSettings : public PhSettings {
public:
  int quality = 2;
  bool verbose = false;
  std::string apiKey;
};

class ToolTestReadOnlySettings : public PhSettings {
public:
  int computed = 7;
};

Json sectionNamed(const Json &sections, const std::string &name) {
  for (const auto &section : sections.elements())
    if (section.value("section", std::string{}) == name)
      return section;
  return {};
}

} // namespace

PH_REGISTRATION {
  PhType<ToolTestSettings>("ToolTestSettings")
      .module("Settings")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Description, "Settings the tool tests drive.")
      .property("quality", &ToolTestSettings::quality)
      .property("verbose", &ToolTestSettings::verbose)
      .property("apiKey", &ToolTestSettings::apiKey)
      .meta(PhMeta::Secret);

  PhType<ToolTestReadOnlySettings>("ToolTestReadOnlySettings")
      .module("Settings")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .readonly_property("computed", [](const ToolTestReadOnlySettings &s) {
        return s.computed;
      });
}

namespace {

class PhSettingsToolsTest : public ::testing::Test {
protected:
  void SetUp() override {
    PhEngine::instance().registerSubsystem(
        std::make_unique<PhSettingsServer>());
    _server = PhEngine::instance().findSubsystem<PhSettingsServer>();
    ASSERT_NE(_server, nullptr);
    _server->initialize();
    _catalog.installReflectionTools();
  }

  void TearDown() override {
    if (_server)
      _server->finalize();
  }

  Json get(const std::string &section, const std::string &property) {
    return _catalog.call("object_get", Json::object({{"settings", section},
                                                     {"property", property}}));
  }

  Json getAll(const std::string &section) {
    return _catalog.call("object_get_many",
                         Json::object({{"settings", section}}));
  }

  Json set(const std::string &section, const std::string &property,
           const Json &value) {
    return _catalog.call("object_set", Json::object({{"settings", section},
                                                     {"property", property},
                                                     {"value", value}}));
  }

  PhToolCatalog _catalog;
  PhSettingsServer *_server = nullptr;
};

TEST_F(PhSettingsToolsTest, ListsSectionsWithScopeAndDomain) {
  const Json sections = _catalog.call(
      "object_call",
      Json::object({{"subsystem", "SettingsServer"}, {"method", "sections"}}));
  ASSERT_TRUE(sections.isArray()) << sections.toJson();

  const Json section = sectionNamed(sections, "ToolTestSettings");
  ASSERT_FALSE(section.isNull()) << "a registered section must be listed";
  EXPECT_EQ(section["scope"], "User");
  EXPECT_EQ(section["domain"], "Runtime");
  EXPECT_EQ(section["description"], "Settings the tool tests drive.");

  bool sawSecretFlag = false;
  for (const auto &property : section["properties"].elements())
    if (property["name"] == "apiKey")
      sawSecretFlag = property["secret"].asBool();
  EXPECT_TRUE(sawSecretFlag) << "the listing must say which values are secrets";

  // Reading the listing never asks for approval.
  EXPECT_TRUE(_catalog.isReadOnly(
      "object_call",
      Json::object({{"subsystem", "SettingsServer"}, {"method", "sections"}})));
}

TEST_F(PhSettingsToolsTest, GetsValues) {
  PhSettingsServer::section<ToolTestSettings>()->quality = 5;

  const Json all = getAll("ToolTestSettings");
  EXPECT_EQ(all["quality"], 5) << all.toJson();
  EXPECT_EQ(all["verbose"], false);

  EXPECT_EQ(get("ToolTestSettings", "quality"), 5);
}

TEST_F(PhSettingsToolsTest, NeverRevealsASecret) {
  PhSettingsServer::section<ToolTestSettings>()->apiKey = "sk-do-not-leak";

  const Json values = getAll("ToolTestSettings");
  EXPECT_EQ(values["apiKey"], "<set>")
      << "a secret reports only that it is configured";
  EXPECT_EQ(values.toJson().find("sk-do-not-leak"), std::string::npos);
  EXPECT_EQ(get("ToolTestSettings", "apiKey"), "<set>");

  PhSettingsServer::section<ToolTestSettings>()->apiKey.clear();
  EXPECT_EQ(getAll("ToolTestSettings")["apiKey"], "<unset>");
}

TEST_F(PhSettingsToolsTest, RefusesToWriteASecret) {
  EXPECT_THROW(set("ToolTestSettings", "apiKey", "sk-injected"),
               std::runtime_error);
  EXPECT_TRUE(PhSettingsServer::section<ToolTestSettings>()->apiKey.empty())
      << "an agent that could set a credential could redirect the editor";
}

TEST_F(PhSettingsToolsTest, SetsValues) {
  EXPECT_EQ(set("ToolTestSettings", "quality", 9), true);
  EXPECT_EQ(PhSettingsServer::section<ToolTestSettings>()->quality, 9);
  EXPECT_EQ(get("ToolTestSettings", "quality"), 9);

  // Writing a section is never waved through, whatever the method marks say.
  EXPECT_FALSE(_catalog.isReadOnly(
      "object_set", Json::object({{"settings", "ToolTestSettings"},
                                  {"property", "quality"}})));
}

TEST_F(PhSettingsToolsTest, RefusesReadOnlyAndUnknownNames) {
  EXPECT_THROW(set("ToolTestReadOnlySettings", "computed", 1),
               std::runtime_error);

  EXPECT_THROW(getAll("NoSuchThing"), std::runtime_error);
  EXPECT_THROW(get("ToolTestSettings", "nope"), std::runtime_error);
}

// A section stays out of the object registry: it is reached by being named,
// never by sweeping what the engine holds.
TEST_F(PhSettingsToolsTest, ASectionIsNotAnObject) {
  EXPECT_THROW(
      _catalog.call("object_get", Json::object({{"object", "ToolTestSettings"},
                                                {"property", "quality"}})),
      std::runtime_error);

  const Json described = _catalog.call(
      "object_describe", Json::object({{"settings", "ToolTestSettings"}}));
  bool sawQuality = false;
  for (const auto &property : described["properties"].elements())
    sawQuality |= property.value("name", std::string()) == "quality";
  EXPECT_TRUE(sawQuality) << described.toJson();
}

} // namespace
