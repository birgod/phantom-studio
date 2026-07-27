// The settings tool surface. Sections reach an AI only through these, because
// a section is deliberately absent from the object registry the generic
// object_* tools resolve through -- a section can hold a credential.

#include "PhEngine.hpp"
#include "PhReflection.hpp"
#include "PhSettingsServer.hpp"
#include "PhToolCatalog.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <gtest/gtest.h>
#include <string>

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

std::string sectionName(const Json &sections, const std::string &name) {
  for (const auto &section : sections)
    if (section.value("section", std::string{}) == name)
      return section.dump();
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
      .meta(PhMeta::Secret, true);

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
    PhEngine::getInstance().registerSubsystem(
        std::make_unique<PhSettingsServer>());
    _server = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
    ASSERT_NE(_server, nullptr);
    _server->initialize();
    _catalog.installSettingsTools();
  }

  void TearDown() override {
    if (_server)
      _server->finalize();
  }

  PhToolCatalog _catalog;
  PhSettingsServer *_server = nullptr;
};

TEST_F(PhSettingsToolsTest, ListsSectionsWithScopeAndDomain) {
  const Json sections = _catalog.call("settings_list", Json::object());
  ASSERT_TRUE(sections.is_array());

  const std::string found = sectionName(sections, "ToolTestSettings");
  ASSERT_FALSE(found.empty()) << "a registered section must be listed";
  const Json section = Json::parse(found);
  EXPECT_EQ(section["scope"], "User");
  EXPECT_EQ(section["domain"], "Runtime");
  EXPECT_EQ(section["description"], "Settings the tool tests drive.");

  bool sawSecretFlag = false;
  for (const auto &property : section["properties"])
    if (property["name"] == "apiKey")
      sawSecretFlag = property["secret"].get<bool>();
  EXPECT_TRUE(sawSecretFlag) << "the listing must say which values are secrets";
}

TEST_F(PhSettingsToolsTest, GetsValues) {
  PhSettingsServer::section<ToolTestSettings>()->quality = 5;

  const Json all =
      _catalog.call("settings_get", Json{{"section", "ToolTestSettings"}});
  EXPECT_EQ(all["quality"], 5);
  EXPECT_EQ(all["verbose"], false);

  const Json one = _catalog.call(
      "settings_get",
      Json{{"section", "ToolTestSettings"}, {"property", "quality"}});
  EXPECT_EQ(one.size(), 1u);
  EXPECT_EQ(one["quality"], 5);
}

TEST_F(PhSettingsToolsTest, NeverRevealsASecret) {
  PhSettingsServer::section<ToolTestSettings>()->apiKey = "sk-do-not-leak";

  const Json values =
      _catalog.call("settings_get", Json{{"section", "ToolTestSettings"}});
  EXPECT_EQ(values["apiKey"], "<set>")
      << "a secret reports only that it is configured";
  EXPECT_EQ(values.dump().find("sk-do-not-leak"), std::string::npos);

  PhSettingsServer::section<ToolTestSettings>()->apiKey.clear();
  EXPECT_EQ(_catalog.call("settings_get",
                          Json{{"section", "ToolTestSettings"}})["apiKey"],
            "<unset>");
}

TEST_F(PhSettingsToolsTest, RefusesToWriteASecret) {
  EXPECT_THROW(_catalog.call("settings_set",
                             Json{{"section", "ToolTestSettings"},
                                  {"property", "apiKey"},
                                  {"value", "sk-injected"}}),
               std::runtime_error);
  EXPECT_TRUE(PhSettingsServer::section<ToolTestSettings>()->apiKey.empty())
      << "an agent that could set a credential could redirect the editor";
}

TEST_F(PhSettingsToolsTest, SetsValues) {
  const Json result = _catalog.call("settings_set",
                                    Json{{"section", "ToolTestSettings"},
                                         {"property", "quality"},
                                         {"value", 9}});
  EXPECT_EQ(result["value"], 9);
  EXPECT_EQ(PhSettingsServer::section<ToolTestSettings>()->quality, 9);
}

TEST_F(PhSettingsToolsTest, RefusesReadOnlyAndUnknownNames) {
  EXPECT_THROW(_catalog.call("settings_set",
                             Json{{"section", "ToolTestReadOnlySettings"},
                                  {"property", "computed"},
                                  {"value", 1}}),
               std::runtime_error);

  EXPECT_THROW(_catalog.call("settings_get", Json{{"section", "NoSuchThing"}}),
               std::runtime_error);
  EXPECT_THROW(_catalog.call("settings_get",
                             Json{{"section", "ToolTestSettings"},
                                  {"property", "nope"}}),
               std::runtime_error);
}

} // namespace
