// The settings layer: sections are found through reflection, persisted as a
// diff against their defaults, and kept apart by scope and domain.

#include <core/PhObjectMeta.hpp>
#include <gpu/PhGpuSettings.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneSettings.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhEngineConfig.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// Sections declared exactly as production code would declare them. They exist
// only in this binary, which is the point: nothing central lists them.
class TestSceneSettings : public PhSettings {
public:
  float fixedTimeStep = 1.0f / 60.0f;
  bool autoStart = false;
  int appliedCount = 0;

  void applied() override { ++appliedCount; }
};

class TestThemeSettings : public PhSettings {
public:
  std::string theme = "dark";
};

// Project scope with a credential on it: a declaration mistake the save path
// has to refuse rather than trust.
class TestBadSecretSettings : public PhSettings {
public:
  std::string apiKey;
};

class TestUserSecretSettings : public PhSettings {
public:
  std::string apiKey;
};

std::string readFile(const fs::path &path) {
  std::ifstream in(path);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

class PhSettingsTest : public ::testing::Test {
protected:
  void SetUp() override {
    _dir =
        fs::temp_directory_path() /
        ("ph-settings-" +
         std::to_string(
             ::testing::UnitTest::GetInstance()->current_test_info()->line()) +
         std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(_dir);
    _server.initialize();
  }

  void TearDown() override {
    _server.finalize();
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  std::string path(const std::string &name) const {
    return (_dir / name).string();
  }

  template <typename T> PhTypeInfo *typeOf() const {
    return PhTypeRegistry::getType<T>();
  }

  fs::path _dir;
  PhSettingsServer _server;
};

} // namespace

PH_REGISTRATION {
  PhType<TestSceneSettings>("TestSceneSettings")
      .module("Settings")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .property("fixedTimeStep", &TestSceneSettings::fixedTimeStep)
      .property("autoStart", &TestSceneSettings::autoStart);

  PhType<TestThemeSettings>("TestThemeSettings")
      .module("Settings")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .property("theme", &TestThemeSettings::theme);

  PhType<TestBadSecretSettings>("TestBadSecretSettings")
      .module("Settings")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .property("apiKey", &TestBadSecretSettings::apiKey)
      .meta(PhMeta::Secret);

  PhType<TestUserSecretSettings>("TestUserSecretSettings")
      .module("Settings")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .property("apiKey", &TestUserSecretSettings::apiKey)
      .meta(PhMeta::Secret);
}

TEST_F(PhSettingsTest, DiscoversSectionsThroughReflection) {
  auto *scene = PhSettingsServer::section<TestSceneSettings>();
  ASSERT_NE(scene, nullptr) << "a registered section must exist without being "
                               "listed anywhere";
  EXPECT_FLOAT_EQ(scene->fixedTimeStep, 1.0f / 60.0f);

  EXPECT_EQ(PhSettingsServer::scopeOf(typeOf<TestSceneSettings>()),
            PhSettingsScope::Project);
  EXPECT_EQ(PhSettingsServer::domainOf(typeOf<TestSceneSettings>()),
            PhSettingsDomain::Runtime);
  EXPECT_EQ(PhSettingsServer::scopeOf(typeOf<TestThemeSettings>()),
            PhSettingsScope::User);
  EXPECT_EQ(PhSettingsServer::domainOf(typeOf<TestThemeSettings>()),
            PhSettingsDomain::Editor);
}

TEST_F(PhSettingsTest, SectionsAreGroupedByScopeAndDomain) {
  const auto projectRuntime =
      _server.sectionTypes(PhSettingsScope::Project, PhSettingsDomain::Runtime);
  const auto userEditor =
      _server.sectionTypes(PhSettingsScope::User, PhSettingsDomain::Editor);

  EXPECT_NE(std::find(projectRuntime.begin(), projectRuntime.end(),
                      typeOf<TestSceneSettings>()),
            projectRuntime.end());
  EXPECT_EQ(std::find(projectRuntime.begin(), projectRuntime.end(),
                      typeOf<TestThemeSettings>()),
            projectRuntime.end());
  EXPECT_NE(std::find(userEditor.begin(), userEditor.end(),
                      typeOf<TestThemeSettings>()),
            userEditor.end());
}

TEST_F(PhSettingsTest, WritesOnlyWhatDiffersFromTheDefaults) {
  const std::string file = path("settings.toml");

  // Nothing touched yet: the file exists but names no section.
  ASSERT_TRUE(_server.saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));
  EXPECT_EQ(readFile(file).find("TestSceneSettings"), std::string::npos);

  PhSettingsServer::section<TestSceneSettings>()->autoStart = true;
  ASSERT_TRUE(_server.saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));

  const std::string text = readFile(file);
  EXPECT_NE(text.find("TestSceneSettings"), std::string::npos);
  EXPECT_NE(text.find("autoStart"), std::string::npos);
  // Still at its default, so it must not be pinned in the file.
  EXPECT_EQ(text.find("fixedTimeStep"), std::string::npos);
}

TEST_F(PhSettingsTest, RoundTripsThroughAFile) {
  const std::string file = path("settings.toml");

  auto *scene = PhSettingsServer::section<TestSceneSettings>();
  scene->fixedTimeStep = 0.008f;
  scene->autoStart = true;
  ASSERT_TRUE(_server.saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));

  scene->fixedTimeStep = 999.0f;
  scene->autoStart = false;
  ASSERT_TRUE(_server.loadFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));

  EXPECT_FLOAT_EQ(scene->fixedTimeStep, 0.008f);
  EXPECT_TRUE(scene->autoStart);
}

TEST_F(PhSettingsTest, KeepsEntriesOfSectionsThisBuildDoesNotKnow) {
  const std::string file = path("settings.toml");
  {
    std::ofstream out(file);
    out << "[TestSceneSettings]\nautoStart = true\n\n"
        << "[SomeUnloadedPluginSettings]\nquality = 3\n";
  }

  ASSERT_TRUE(_server.loadFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));
  EXPECT_TRUE(PhSettingsServer::section<TestSceneSettings>()->autoStart);

  ASSERT_TRUE(_server.saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));

  const std::string text = readFile(file);
  EXPECT_NE(text.find("SomeUnloadedPluginSettings"), std::string::npos)
      << "opening a project without a plugin must not delete its settings";
  EXPECT_NE(text.find("quality"), std::string::npos);
}

TEST_F(PhSettingsTest, NeverWritesASecretIntoACommittedFile) {
  const std::string projectFile = path("settings.toml");
  const std::string userFile = path("user-settings.toml");

  PhSettingsServer::section<TestBadSecretSettings>()->apiKey = "sk-committed";
  PhSettingsServer::section<TestUserSecretSettings>()->apiKey = "sk-personal";

  ASSERT_TRUE(_server.saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, projectFile));
  ASSERT_TRUE(_server.saveFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               userFile));

  EXPECT_EQ(readFile(projectFile).find("sk-committed"), std::string::npos)
      << "a secret declared on a Project section must be refused, not written";
  EXPECT_NE(readFile(userFile).find("sk-personal"), std::string::npos)
      << "the User file is where a secret is allowed to live";
}

TEST_F(PhSettingsTest, LeavesFilesOfPairsItOwnsNoSectionsFor) {
  // Nothing declares Project/Editor in this binary.
  const std::string file = path("editor.toml");
  {
    std::ofstream out(file);
    out << "[session]\nsomething = \"untouched\"\n";
  }

  EXPECT_FALSE(_server.saveFile(PhSettingsScope::Project,
                                PhSettingsDomain::Editor, file));
  EXPECT_NE(readFile(file).find("untouched"), std::string::npos)
      << "a file the settings layer owns no section in must be left alone";
}

TEST_F(PhSettingsTest, WithoutAProjectNothingIsWrittenWhereTheProcessIs) {
  const fs::path project = PhFilePath::projectRoot();
  const fs::path here = fs::current_path();
  PhFilePath::setProjectRoot({});
  fs::current_path(_dir);
  {
    std::ofstream out(path("settings.toml"));
    out << "[TestSceneSettings]\nautoStart = true\n";
  }

  _server.loadScope(PhSettingsScope::Project);
  EXPECT_FALSE(PhSettingsServer::section<TestSceneSettings>()->autoStart)
      << "a file where the process is, read as the project's";
  ASSERT_TRUE(_server.setValue(typeOf<TestSceneSettings>(), "fixedTimeStep",
                               PhVariant(0.5)));
  _server.saveScope(PhSettingsScope::Project);
  EXPECT_EQ(readFile(path("settings.toml")).find("fixedTimeStep"),
            std::string::npos);
  EXPECT_FLOAT_EQ(PhSettingsServer::section<TestSceneSettings>()->fixedTimeStep,
                  0.5f);

  fs::current_path(here);
  PhFilePath::setProjectRoot(project);
}

TEST_F(PhSettingsTest, AppliesAndNotifiesOnEdit) {
  auto *scene = PhSettingsServer::section<TestSceneSettings>();
  const int before = scene->appliedCount;

  std::string changedProperty;
  PhTypeInfo *changedType = nullptr;
  const auto id =
      _server.changed().connect([&](const PhSettingsChangedEvent &event) {
        changedType = event.type;
        changedProperty = event.property;
      });

  ASSERT_TRUE(_server.setValue(typeOf<TestSceneSettings>(), "fixedTimeStep",
                               PhVariant(0.02f)));

  EXPECT_FLOAT_EQ(scene->fixedTimeStep, 0.02f);
  EXPECT_EQ(changedType, typeOf<TestSceneSettings>());
  EXPECT_EQ(changedProperty, "fixedTimeStep");
  EXPECT_EQ(scene->appliedCount, before + 1);

  _server.changed().disconnect(id);
  ASSERT_TRUE(_server.setValue(typeOf<TestSceneSettings>(), "autoStart",
                               PhVariant(true)));
  EXPECT_EQ(changedProperty, "fixedTimeStep") << "removed callback still fired";
}

// A file holds only what differs from the defaults, so what it does not mention
// is the default -- not whatever the project opened before this one left
// behind.
TEST_F(PhSettingsTest, LoadingReplacesWhatTheFileIsSilentAbout) {
  const std::string file = path("settings.toml");
  {
    std::ofstream out(file);
    out << "[TestSceneSettings]\nautoStart = true\n";
  }

  auto *scene = PhSettingsServer::section<TestSceneSettings>();
  scene->fixedTimeStep = 0.5f; // as the previous project had it
  scene->autoStart = false;

  ASSERT_TRUE(_server.loadFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, file));
  EXPECT_TRUE(scene->autoStart) << "what the file says";
  EXPECT_FLOAT_EQ(scene->fixedTimeStep, 1.0f / 60.0f)
      << "and the default for what it does not say";
}

TEST_F(PhSettingsTest, LoadingAFileThatIsNotThereGoesBackToTheDefaults) {
  auto *scene = PhSettingsServer::section<TestSceneSettings>();
  scene->fixedTimeStep = 0.5f;
  scene->autoStart = true;
  const int before = scene->appliedCount;

  // A project that has never saved a setting has no file at all.
  EXPECT_FALSE(_server.loadFile(PhSettingsScope::Project,
                                PhSettingsDomain::Runtime,
                                path("never-written.toml")));
  EXPECT_FLOAT_EQ(scene->fixedTimeStep, 1.0f / 60.0f);
  EXPECT_FALSE(scene->autoStart);
  EXPECT_EQ(scene->appliedCount, before + 1)
      << "whoever acts on the section has to hear that it changed";

  // Already at the defaults: nothing happened, so nothing is announced.
  EXPECT_FALSE(_server.loadFile(PhSettingsScope::Project,
                                PhSettingsDomain::Runtime,
                                path("never-written.toml")));
  EXPECT_EQ(scene->appliedCount, before + 1);
}

// The entries kept for sections this build does not know belong to the file
// they were read from. Carried into the next project's file, they would be
// somebody else's plugin settings written into a project that never had them.
TEST_F(PhSettingsTest, EntriesKeptForUnknownSectionsStayWithTheirOwnFile) {
  const std::string first = path("first.toml");
  const std::string second = path("second.toml");
  {
    std::ofstream out(first);
    out << "[SomePluginNotLoadedHere]\nvalue = 3\n";
  }
  ASSERT_TRUE(_server.loadFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, first));
  EXPECT_FALSE(_server.loadFile(PhSettingsScope::Project,
                                PhSettingsDomain::Runtime, second));

  PhSettingsServer::section<TestSceneSettings>()->autoStart = true;
  ASSERT_TRUE(_server.saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, second));
  EXPECT_EQ(readFile(second).find("SomePluginNotLoadedHere"),
            std::string::npos);
}

// An application brings a first answer to what each machine says for itself.
// The machine's own takes its place, a section at a time.
TEST_F(PhSettingsTest, AMachinesFileIsReadOverTheDefaultsBroughtAlong) {
  const auto write = [&](const char *name, const std::string &text) {
    std::ofstream(_dir / name) << text;
    return path(name);
  };
  _server.setUserDefaults(write(
      "defaults.toml", "[GpuSettings]\nmsaa = \"X2\"\n"
                       "[TestUserSecretSettings]\napiKey = \"theirs\"\n"));
  _server.loadFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                   path("absent.toml"));
  EXPECT_EQ(PhSettingsServer::section<PhGpuSettings>()->msaa, PhMsaaMode::X2);
  EXPECT_EQ(PhSettingsServer::section<TestUserSecretSettings>()->apiKey,
            "theirs");

  _server.loadFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                   write("own.toml", "[GpuSettings]\nmsaa = \"X8\"\n"));
  EXPECT_EQ(PhSettingsServer::section<PhGpuSettings>()->msaa, PhMsaaMode::X8);
  EXPECT_EQ(PhSettingsServer::section<TestUserSecretSettings>()->apiKey,
            "theirs");
  const PhArchive changed = _server.changesOf("GpuSettings");
  EXPECT_EQ(changed.members().size(), 1u);
  for (const char *silent : {"TestSceneSettings", "NoSuchSettings"}) {
    const PhArchive nothing = _server.changesOf(silent);
    EXPECT_TRUE(nothing.members().empty()) << silent;
  }
}

TEST_F(PhSettingsTest, ResetsToDefaults) {
  auto *scene = PhSettingsServer::section<TestSceneSettings>();
  scene->fixedTimeStep = 0.5f;
  scene->autoStart = true;

  _server.resetToDefaults(typeOf<TestSceneSettings>());

  EXPECT_FLOAT_EQ(scene->fixedTimeStep, 1.0f / 60.0f);
  EXPECT_FALSE(scene->autoStart);
}

// The sections the engine actually ships, checked through the same layer.

TEST_F(PhSettingsTest, ShippedSectionsDeclareTheirScopeAndDomain) {
  // Hardware-dependent, so personal; honoured by the renderer, so Runtime.
  EXPECT_EQ(PhSettingsServer::scopeOf(typeOf<PhGpuSettings>()),
            PhSettingsScope::User);
  EXPECT_EQ(PhSettingsServer::domainOf(typeOf<PhGpuSettings>()),
            PhSettingsDomain::Runtime);
  EXPECT_EQ(PhSettingsServer::section<PhGpuSettings>()->msaa, PhMsaaMode::Auto);

  // A property of the project, so committed.
  EXPECT_EQ(PhSettingsServer::scopeOf(typeOf<PhSceneSettings>()),
            PhSettingsScope::Project);
  EXPECT_EQ(PhSettingsServer::domainOf(typeOf<PhSceneSettings>()),
            PhSettingsDomain::Runtime);
}

// A secret an asset names is this machine's, never the project's, and the
// one place that reads it hands it over by name.
TEST_F(PhSettingsTest, ASecretIsTheMachinesAndFoundByName) {
  EXPECT_EQ(PhSettingsServer::scopeOf(typeOf<PhCredentialSettings>()),
            PhSettingsScope::User);
  PhSettingsServer::section<PhCredentialSettings>()->secrets["museum-db"] =
      "s3cret";
  EXPECT_EQ(phSecret("museum-db"), "s3cret");
  EXPECT_FALSE(phSecret("nobody-has-this"));
  EXPECT_FALSE(phSecret(""));
}

TEST(PhEngineConfigSecretTest, ALaunchGivesNamesAndVariables) {
  PhEngineConfig config;
  EXPECT_TRUE(config.addSecret("museum-db=s3=cret"));
  EXPECT_EQ(config.secrets.at("museum-db"), "s3=cret");
  EXPECT_FALSE(config.addSecret("no-equals"));
  EXPECT_FALSE(config.addSecret("=x"));
  EXPECT_EQ(PhEngineConfig::secretVariable("museum-db.v2"),
            "PH_SECRET_MUSEUM_DB_V2");
}

TEST_F(PhSettingsTest, EnumsRoundTripByName) {
  const std::string file = path("settings.toml");

  PhSettingsServer::section<PhGpuSettings>()->msaa = PhMsaaMode::X2;
  ASSERT_TRUE(
      _server.saveFile(PhSettingsScope::User, PhSettingsDomain::Runtime, file));
  EXPECT_NE(readFile(file).find("X2"), std::string::npos)
      << "an enum belongs in the file by name, not as an opaque number";

  PhSettingsServer::section<PhGpuSettings>()->msaa = PhMsaaMode::X8;
  ASSERT_TRUE(
      _server.loadFile(PhSettingsScope::User, PhSettingsDomain::Runtime, file));
  EXPECT_EQ(PhSettingsServer::section<PhGpuSettings>()->msaa, PhMsaaMode::X2);
}

TEST_F(PhSettingsTest, NewScenesTakeTheProjectFrameRate) {
  PhSettingsServer::section<PhSceneSettings>()->defaultFrameRate =
      PhFrameRate::Fps_25;

  PhScene3d scene;
  EXPECT_EQ(scene.frameRate(), PhFrameRate::Fps_25);
  EXPECT_FLOAT_EQ(scene.resolvedFps(), 25.0f);
}
