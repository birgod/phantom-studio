#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/component/PhAddComponentByTypeCommand.hpp>
#include <core/PhProvided.hpp>
#include <core/PhVersion.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhWebhookSignature.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginAbi.hpp>
#include <plugin/PhPluginArchive.hpp>
#include <plugin/PhPluginCatalog.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <plugin/PhPluginServer.hpp>
#include <plugin/PhPluginSettings.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <settings/PhSettingsServer.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <miniz.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

fs::path testPath(const char *name) {
  const auto path = fs::temp_directory_path() / name;
  std::error_code error;
  fs::remove_all(path, error);
  return path;
}

long currentPid() {
#ifdef _WIN32
  return static_cast<long>(_getpid());
#else
  return static_cast<long>(getpid());
#endif
}

// Past any pid either platform hands out, so nothing can answer for it.
constexpr const char *DeadPid = "2147483600";

// The real test plugins (PhTestPluginA / PhTestPluginB) are built into their
// own directory and report what was called on them through this file, which is
// the only channel that survives the library boundary being exercised.
class PluginLifecycle : public ::testing::Test {
protected:
  // Test name plus process id: enough to keep concurrent ctest processes, and
  // repeated runs of the same binary, out of each other's temporary files.
  static std::string uniqueName() {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    return std::string(info ? info->name() : "unknown") + "-" +
           std::to_string(
#ifdef _WIN32
               _getpid()
#else
               getpid()
#endif
           );
  }

  void SetUp() override {
    // Per test, not per binary: ctest runs these as concurrent processes, and a
    // shared path would have them reading each other's events. The cache goes
    // with it -- the crash markers live there, and one test's marker must not
    // hold back another test's plugin.
    _log =
        fs::temp_directory_path() / ("phantom-plugin-" + uniqueName() + ".log");
    _cache = fs::temp_directory_path() / ("phantom-cache-" + uniqueName());
    std::error_code error;
    fs::remove_all(_cache, error);
    PhFilePath::setCacheRoot(_cache);
    fs::remove(_log, error);
    PhEnvironment::set("PH_TEST_PLUGIN_LOG", _log.string());
  }

  void TearDown() override {
    std::error_code error;
    fs::remove(_log, error);
    fs::remove_all(_cache, error);
    PhEnvironment::unset("PH_TEST_PLUGIN_LOG");
  }

  std::vector<std::string> events() const {
    std::vector<std::string> lines;
    std::ifstream file(_log);
    for (std::string line; std::getline(file, line);)
      if (!line.empty())
        lines.push_back(line);
    return lines;
  }

  int count(const std::string &event) const {
    const auto log = events();
    return static_cast<int>(std::count(log.begin(), log.end(), event));
  }

  fs::path _log;
  fs::path _cache;
};

// Dependency resolution needs manifests the built bundles do not have, so these
// tests write their own around a copy of a real test module. Bundles are cheap;
// the code being exercised is the resolver, not the loader.
class PluginDependencies : public PluginLifecycle {
protected:
  void SetUp() override {
    PluginLifecycle::SetUp();
    _root = fs::temp_directory_path() / ("phantom-plugin-" + uniqueName());
    std::error_code error;
    fs::remove_all(_root, error);
    fs::create_directories(_root);
  }

  void TearDown() override {
    std::error_code error;
    fs::remove_all(_root, error);
    PluginLifecycle::TearDown();
  }

  // `module` is A, B, C or D: which built test plugin this bundle points at,
  // and so what it does when it initializes.
  void writeBundle(const std::string &id, const std::string &module,
                   const std::vector<std::string> &extra) {
    const fs::path bundle = _root / id;
    fs::create_directories(bundle);

    fs::path real = fs::path(PH_TEST_PLUGIN_DIR) / ("Test" + module);
    if (module == "D")
      real = fs::path(PH_TEST_PLUGIN_DIR) / "modules" / "TestD";
    real = real / "bin" / PH_TEST_PLATFORM_TAG;
    // The stem carries whatever prefix the platform's linker adds -- "lib" on
    // Linux and macOS, nothing on Windows. Matching it exactly found no module
    // at all here, which left every test in this fixture failing on a build
    // that was otherwise fine.
    const std::string expected = "PhTestPlugin" + module;
    fs::path modulePath;
    for (const auto &entry : fs::directory_iterator(real)) {
      const auto &path = entry.path();
      const std::string stem = path.stem().string();
      if ((stem == expected || stem == "lib" + expected) &&
#ifdef _WIN32
          path.extension() == ".dll"
#elif defined(__APPLE__)
          path.extension() == ".dylib"
#else
          path.extension() == ".so"
#endif
      )
        modulePath = entry.path();
    }
    ASSERT_FALSE(modulePath.empty())
        << "no test plugin module in " << real.string();

    // A copy: one file under two ids is one library to the loader, and what it
    // registers is the first one's.
    fs::copy_file(modulePath, bundle / modulePath.filename(),
                  fs::copy_options::overwrite_existing);

    std::ofstream manifest(bundle / "plugin.toml");
    manifest << "[plugin]\nid = \"" << id << "\"\nversion = \"1.0.0\"\napi = \""
             << PH_PLUGIN_ABI_EPOCH << "\"\n";
    for (const auto &piece : extra)
      manifest << "\n" << piece;
    manifest << "\n[[library]]\nplatform = \"" << PH_TEST_PLATFORM_TAG
             << "\"\nmodule = \"" << modulePath.filename().string() << "\"\n";
  }

  fs::path _root;
};

} // namespace

TEST(PhPluginServerTest, MissingDirectoryIsOptional) {
  const auto path = testPath("phantom-missing-plugin-directory-test");
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));
  EXPECT_EQ(server.loadedPluginCount(), 0u);
}

TEST(PhPluginServerTest, EmptyDirectoryIsAccepted) {
  const auto path = testPath("phantom-empty-plugin-directory-test");
  ASSERT_TRUE(fs::create_directories(path));
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));
  EXPECT_EQ(server.loadedPluginCount(), 0u);

  std::error_code error;
  fs::remove_all(path, error);
}

TEST(PhPluginServerTest, InvalidDirectoryPathIsSkipped) {
  const auto path = testPath("phantom-plugin-directory-file-test");
  {
    std::ofstream file(path);
    ASSERT_TRUE(file.good());
    file << "not a directory";
  }
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));

  std::error_code error;
  fs::remove(path, error);
}

TEST(PhPluginServerTest, LifecycleCallsWithoutPluginsAreNoOps) {
  PhPluginServer server;

  EXPECT_NO_THROW(server.initializePlugins());
  EXPECT_NO_THROW(server.finalizePlugins());
  EXPECT_NO_THROW(server.unloadPlugin("NothingWasLoaded"));
}

// Loading is only dlopen + createPlugin(): PhEngine needs the module's types in
// the registry while the subsystems start, but no plugin code may run against a
// half-built engine.
TEST_F(PluginLifecycle, LoadingDoesNotInitialize) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_EQ(server.loadedPluginCount(), 2u);
  EXPECT_TRUE(events().empty());
}

// --- Dependency resolution -------------------------------------------------

TEST(PhPluginVersionTest, RangesReadTheWayPeopleWriteThem) {
  EXPECT_TRUE(PhPluginManifest::satisfies("1.2.3", ""));
  EXPECT_TRUE(PhPluginManifest::satisfies("1.2.3", "1.0"));
  EXPECT_TRUE(PhPluginManifest::satisfies("1.2.3", ">=1.2, <2.0"));
  EXPECT_FALSE(PhPluginManifest::satisfies("2.0.0", ">=1.2, <2.0"));
  EXPECT_FALSE(PhPluginManifest::satisfies("0.9", ">=1.0"));
  EXPECT_TRUE(PhPluginManifest::satisfies("1.2", "==1.2.0"));
  EXPECT_TRUE(PhPluginManifest::satisfies("1.2.1", ">1.2"));
  EXPECT_FALSE(PhPluginManifest::satisfies("1.2.0", ">1.2"));
  // Components compare as numbers, not as text.
  EXPECT_TRUE(PhPluginManifest::satisfies("1.10.0", ">1.9.0"));
}

TEST_F(PluginDependencies, MissingDependencyLeavesTheReason) {
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Nope\"\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());

  const auto *info = server.pluginInfo("Alpha");
  ASSERT_NE(info, nullptr);
  EXPECT_EQ(info->state, PhPluginState::Unresolved);
  EXPECT_NE(info->statusMessage.find("Nope"), std::string::npos);
  EXPECT_TRUE(events().empty());
}

TEST_F(PluginDependencies, OptionalDependencyDoesNotBlock) {
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Nope\"\noptional = true\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());
  server.initializePlugins();

  EXPECT_EQ(server.pluginInfo("Alpha")->state, PhPluginState::Active);
}

TEST_F(PluginDependencies, VersionRangeIsEnforced) {
  writeBundle("Beta", "B", {});
  writeBundle("Alpha", "A",
              {"[[depends]]\nid = \"Beta\"\nversion = \">=2.0\"\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());

  const auto *info = server.pluginInfo("Alpha");
  ASSERT_NE(info, nullptr);
  EXPECT_EQ(info->state, PhPluginState::Unresolved);
  EXPECT_NE(info->statusMessage.find("1.0.0"), std::string::npos);
}

// The order is observable: Alpha sorts first by name, but depends on Beta, so
// Beta has to initialize first.
TEST_F(PluginDependencies, DependenciesInitializeFirst) {
  writeBundle("Beta", "B", {});
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Beta\"\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());
  server.initializePlugins();

  // B's initialize() fails by design, so only the order it was tried in shows.
  EXPECT_EQ(events(), (std::vector<std::string>{"B:init", "A:init"}));
}

// Teardown is the reverse: a plugin is never finalized while something that
// depends on it is still running.
TEST_F(PluginDependencies, DependentsFinalizeFirst) {
  writeBundle("Beta", "D", {});
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Beta\"\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());
  server.initializePlugins();
  server.finalizePlugins();

  EXPECT_EQ(events(),
            (std::vector<std::string>{"D:init", "A:init", "A:fini", "D:fini"}));
}

TEST_F(PluginDependencies, CycleIsReportedNotBrokenArbitrarily) {
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Beta\"\n"});
  writeBundle("Beta", "A", {"[[depends]]\nid = \"Alpha\"\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());

  const auto *alpha = server.pluginInfo("Alpha");
  ASSERT_NE(alpha, nullptr);
  EXPECT_EQ(alpha->state, PhPluginState::Unresolved);
  EXPECT_NE(alpha->statusMessage.find("cycle"), std::string::npos);
  EXPECT_TRUE(events().empty());
}

TEST_F(PluginLifecycle, PluginsInitializeInLoadOrder) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  EXPECT_EQ(events(), (std::vector<std::string>{"A:init", "B:init"}));
}

TEST_F(PluginLifecycle, AnInitializedPluginIsNotInitializedAgain) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();
  server.initializePlugins();

  EXPECT_EQ(count("A:init"), 1);
}

// A plugin that never initialized must not be finalized, and teardown runs in
// reverse load order.
TEST_F(PluginLifecycle, OnlyInitializedPluginsAreFinalized) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();
  server.finalizePlugins();

  EXPECT_EQ(events(), (std::vector<std::string>{"A:init", "B:init", "A:fini"}));
}

TEST_F(PluginLifecycle, FinalizingTwiceIsSafe) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();
  server.finalizePlugins();
  server.finalizePlugins();

  EXPECT_EQ(count("A:fini"), 1);
}

// Regression: the plugin instance has to be destroyed before its library is
// unmapped, or the shared_ptr deleter calls destroyPlugin in freed code. The
// failing plugin is the one that used to take that path.
TEST_F(PluginLifecycle, TearingDownAfterAFailedInitializeIsSafe) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  EXPECT_NO_THROW(server.finalize());
  EXPECT_EQ(server.loadedPluginCount(), 0u);
}

TEST_F(PluginLifecycle, UnloadFinalizesAnInitializedPlugin) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  server.unloadPlugin("TestA");

  EXPECT_EQ(server.loadedPluginCount(), 1u);
  EXPECT_EQ(count("A:fini"), 1);
}

// A subsystem a plugin registers from initialize() is the plugin's: unloading
// the plugin takes it down -- before the plugin's own finalize(), and before
// its code is unmapped -- without the plugin saying so.
TEST_F(PluginLifecycle, UnloadTakesThePluginsSubsystemsFirst) {
  PhEnvironment::set("PH_TEST_PLUGIN_SUBSYSTEM", "1");
  auto &engine = PhEngine::instance();
  const size_t before = engine.subsystemTypeNames().size();
  {
    PhPluginServer server;
    server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
    server.initializePlugins();
    EXPECT_EQ(engine.subsystemTypeNames().size(), before + 1);

    server.unloadPlugin("TestA");
    EXPECT_EQ(engine.subsystemTypeNames().size(), before);
  }
  PhEnvironment::unset("PH_TEST_PLUGIN_SUBSYSTEM");

  const auto log = events();
  const auto at = [&](const std::string &event) {
    return std::ranges::find(log, event) - log.begin();
  };
  ASSERT_EQ(count("A.subsystem:fini"), 1);
  EXPECT_EQ(count("A.subsystem:destroy"), 1);
  EXPECT_LT(at("A.subsystem:fini"), at("A:fini"));
  EXPECT_LT(at("A.subsystem:destroy"), at("A:fini"));
}

// Bundles are keyed by the id in their manifest, and a second bundle claiming a
// discovered id is ignored rather than resolved by comparing versions.
TEST_F(PluginLifecycle, PluginsAreIdentifiedByTheirManifest) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_TRUE(server.isLoaded("TestA"));
  EXPECT_TRUE(server.isLoaded("TestB"));
  ASSERT_EQ(server.plugins().size(), 3u);

  const auto *manifest = server.manifestOf("TestA");
  ASSERT_NE(manifest, nullptr);
  EXPECT_EQ(manifest->version, "1.0.0");
  EXPECT_FALSE(server.bundleDir("TestA").empty());

  server.loadBundle(server.bundleDir("TestA"));
  EXPECT_EQ(server.loadedPluginCount(), 2u);
}

// Files a plugin makes inside a project are named in its manifest, so that an
// export carries them; {platform} is the platform the export is for.
TEST(PhPluginManifestTest, ProjectFilesAnExportCarriesAreRead) {
  const fs::path bundle = fs::temp_directory_path() / "PhPluginManifestExport";
  fs::remove_all(bundle);
  fs::create_directories(bundle);
  std::ofstream(bundle / "plugin.toml") << R"([plugin]
id = "Exporting"
name = "Exporting"
version = "1.0.0"
api = "1"

[export]
project_files = [".phantom/exporting/{platform}", "exporting.toml"]
)";
  std::string error;
  const PhPluginManifest manifest =
      PhPluginManifest::load(PhFilePath::toUtf8(bundle), &error);
  ASSERT_TRUE(manifest.isValid()) << error;
  EXPECT_EQ(manifest.exportFiles,
            (std::vector<std::string>{".phantom/exporting/{platform}",
                                      "exporting.toml"}));
  EXPECT_TRUE(manifest.exportShips);

  // One that only makes them says it need not be there itself.
  std::ofstream(bundle / "plugin.toml", std::ios::app) << "ship = false\n";
  EXPECT_FALSE(PhPluginManifest::load(PhFilePath::toUtf8(bundle)).exportShips);
  fs::remove_all(bundle);
}

// The plugin built against a different engine ABI. Refused with a reason, and
// without disturbing the plugins around it.
TEST_F(PluginLifecycle, IncompatiblePluginIsRefusedBeforeItRuns) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  const auto *info = server.pluginInfo("TestC");
  ASSERT_NE(info, nullptr);
  EXPECT_EQ(info->state, PhPluginState::Incompatible);
  EXPECT_NE(info->statusMessage.find("API"), std::string::npos);
  EXPECT_FALSE(server.isLoaded("TestC"));

  // Nothing in it ran, and the others are unaffected.
  EXPECT_EQ(count("C:init"), 0);
  EXPECT_EQ(server.pluginInfo("TestA")->state, PhPluginState::Active);
}

// A directory that is not a bundle is not a plugin: discovery keys on
// plugin.toml, so a stray shared object is never mapped.
TEST(PhPluginServerTest, DirectoryWithoutAManifestIsNotAPlugin) {
  const auto path = testPath("phantom-plugin-bundleless-test");
  ASSERT_TRUE(fs::create_directories(path / "NotAPlugin"));
  PhPluginServer server;

  server.loadPluginsFromDirectory(path.string());
  EXPECT_EQ(server.loadedPluginCount(), 0u);

  std::error_code error;
  fs::remove_all(path, error);
}

// --- Which plugin provides which type ---------------------------------------
//
// The registry says whose each type is, so it stays true as a plugin changes
// rather than depending on anyone maintaining a list.
TEST_F(PluginLifecycle, WhatAPluginRegistersIsItsOwn) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_EQ(server.typesOf("TestA"),
            (std::vector<std::string>{
                "TestPluginComponent3d", "TestPluginKind", "TestPluginResource",
                "TestPluginSettings", "TestPluginThing"}));
  EXPECT_EQ(server.pluginForType("TestPluginThing"), "TestA");
  EXPECT_TRUE(server.pluginForType("PluginServer").empty());
  EXPECT_TRUE(server.pluginForType("NoSuchType").empty());
}

// The library itself stays in the process (PhTestPluginResident), and mapped
// again its static initializers do not run: what it registers comes back all
// the same.
TEST_F(PluginLifecycle, UnloadingTakesBackWhatItRegisteredAndLoadingReturnsIt) {
  const auto modules = [] {
    std::vector<std::string> names;
    for (const PhModuleInfo *module : PhTypeRegistry::allModules())
      names.push_back(module->name());
    std::ranges::sort(names);
    return names;
  };
  const auto typesBefore = PhTypeRegistry::typeCount();
  const auto modulesBefore = modules();
  const size_t mathBefore =
      PhTypeRegistry::findModule("Math")->functions().size();

  for (int round = 0; round < 3; ++round) {
    SCOPED_TRACE(round);
    PhPluginServer server;
    server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

    PhTypeInfo *thing = PhTypeRegistry::findType("TestPluginThing");
    ASSERT_NE(thing, nullptr);
    EXPECT_EQ(thing->qualifiedName(), "TestPlugin.Parts.TestPluginThing");
    {
      // Gone before the module is: what destroys it is the module's code.
      const PhVariant made = thing->create();
      EXPECT_EQ(
          thing->getPropertyValue(made.objectRef().get(), "size").toInt32(), 4);
    }
    ASSERT_NE(PhTypeRegistry::findEnumInfo("TestPluginKind"), nullptr);
    const PhModuleInfo *module = PhTypeRegistry::findModule("TestPlugin");
    ASSERT_NE(module, nullptr);
    EXPECT_EQ(module->constants().size(), 1u);
    EXPECT_EQ(module->functions().size(), 1u);
    EXPECT_NE(
        PhTypeRegistry::findModule("Math")->findFunction("testPluginDoubled"),
        nullptr);

    server.unloadPlugin("TestA");

    EXPECT_EQ(PhTypeRegistry::findType("TestPluginThing"), nullptr);
    EXPECT_EQ(PhTypeRegistry::findEnumInfo("TestPluginKind"), nullptr);
    EXPECT_EQ(PhTypeRegistry::typeCount(), typesBefore);
    EXPECT_EQ(modules(), modulesBefore);
    const PhModuleInfo *math = PhTypeRegistry::findModule("Math");
    EXPECT_EQ(math->functions().size(), mathBefore);
    EXPECT_EQ(math->findFunction("testPluginDoubled"), nullptr);
    EXPECT_NE(math->findFunction("deg2rad"), nullptr);
  }
}

TEST_F(PluginLifecycle, ARefusedModuleRegistersNothing) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  ASSERT_EQ(server.pluginInfo("TestC")->state, PhPluginState::Incompatible);
  EXPECT_EQ(count("C:register"), 0);
  EXPECT_EQ(PhTypeRegistry::findType("TestRefusedThing"), nullptr);
  EXPECT_EQ(PhTypeRegistry::findModule("TestRefused"), nullptr);
}

// --- Following the settings -------------------------------------------------
//
// In a started engine whose plugins are the test's own: the ones beside the
// executable are left out.
class PluginSettings : public PluginDependencies {
protected:
  void SetUp() override {
    PluginDependencies::SetUp();
    _user = fs::temp_directory_path() / ("phantom-user-" + uniqueName());
    std::error_code error;
    fs::remove_all(_user, error);
    _root = _user / "plugins";
    fs::create_directories(_root);
    _previousUser = PhFilePath::userRoot();

    _config.userDir = _user.string();
    _config.display = PhEngineDisplay::Off;
    _config.gpu = PhEngineGpu::Off;
    for (const auto &entry :
         fs::directory_iterator(PhFilePath::exeRoot() / "plugins", error))
      _config.disabledPlugins.push_back(entry.path().filename().string());
  }

  void TearDown() override {
    PhEngine::instance().finalize();
    PhFilePath::setUserRoot(_previousUser);
    std::error_code error;
    fs::remove_all(_user, error);
    PluginDependencies::TearDown();
  }

  static PhPluginServer &server() {
    return PhEngine::instance().getSubsystem<PhPluginServer>();
  }
  static PhSettingsServer &settings() {
    return PhEngine::instance().getSubsystem<PhSettingsServer>();
  }
  static bool isActive(const std::string &id) {
    return server().pluginInfo(id)->isActive();
  }

  // A project that uses these, as it says in its settings: `settings` is the
  // PluginSettings table as written.
  std::string writeProjectWith(const std::string &name,
                               const std::string &settings) const {
    const fs::path root = _user / "projects" / name;
    fs::create_directories(root / "assets");
    std::ofstream(root / "phantom.toml")
        << "[phantom]\nname = \"" << name
        << "\"\n[paths]\nassets = \"assets\"\n";
    std::ofstream(root / "settings.toml") << "[PluginSettings]\n" << settings;
    return root.string();
  }
  std::string writeProject(const std::string &name,
                           const std::string &enabled) const {
    return writeProjectWith(name, "enabled = [" + enabled + "]\nformat = 1\n");
  }

  // As the settings page does it: the value, then the word that it changed.
  static void setEnabled(const std::vector<std::string> &ids) {
    PhSettingsServer::section<PhPluginSettings>()->enabled = ids;
    settings().notifyChanged(PhTypeRegistry::getType<PhPluginSettings>(), {});
    PhEngine::instance().update();
  }

  fs::path _user;
  fs::path _previousUser;
  PhEngineConfig _config;
};

// Two plugins with one type in both: the first has it, and the second says so
// rather than leave the type pointing into whichever goes first.
TEST_F(PluginSettings, ATypeAnotherPluginHasIsRefused) {
  writeBundle("Alpha", "A", {});
  writeBundle("Beta", "A", {});
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  EXPECT_TRUE(isActive("Alpha"));
  const PhPluginInfo *beta = server().pluginInfo("Beta");
  EXPECT_EQ(beta->state, PhPluginState::Failed);
  EXPECT_NE(beta->statusMessage.find("which Alpha already has"),
            std::string::npos)
      << beta->statusMessage;
  ASSERT_NE(PhTypeRegistry::findType("TestPluginThing"), nullptr);
  EXPECT_EQ(PhTypeRegistry::findType("TestPluginThing")->owner(), "Alpha");
}

// Installed is not used: a project runs what it lists, and says why the rest
// does not run.
TEST_F(PluginSettings, AProjectRunsWhatItListsAndNothingElse) {
  writeBundle("Alpha", "A", {});
  writeBundle("Beta", "D", {});
  _config.project = writeProject("One", "\"Alpha\"");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(_config.project), nullptr);

  EXPECT_TRUE(isActive("Alpha"));
  const PhPluginInfo *beta = server().pluginInfo("Beta");
  EXPECT_EQ(beta->state, PhPluginState::Disabled);
  EXPECT_EQ(beta->statusMessage, "not used by this project");
  EXPECT_FALSE(beta->enabled);
  EXPECT_TRUE(server().isUsedByProject("Alpha"));
  EXPECT_FALSE(server().isUsedByProject("Beta"));
}

TEST_F(PluginSettings, TurningOneOnStartsItAtOnce) {
  writeBundle("Alpha", "A", {});
  _config.project = writeProject("One", "");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(_config.project), nullptr);
  ASSERT_EQ(server().pluginInfo("Alpha")->state, PhPluginState::Disabled);
  EXPECT_EQ(PhTypeRegistry::findType("TestPluginThing"), nullptr);

  std::vector<std::string> started;
  const auto connection = server().changed().connect(
      [&](const PhPluginsChangedEvent &event) { started = event.started; });
  setEnabled({"Alpha"});
  server().changed().disconnect(connection);

  EXPECT_TRUE(isActive("Alpha"));
  EXPECT_FALSE(server().pluginInfo("Alpha")->restartRequired);
  EXPECT_EQ(started, std::vector<std::string>{"Alpha"});
  EXPECT_NE(PhTypeRegistry::findType("TestPluginThing"), nullptr);
}

// A plugin listed brings what it needs, which says who wanted it.
TEST_F(PluginSettings, TurningOneOnStartsWhatItNeedsToo) {
  writeBundle("Beta", "D", {});
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Beta\"\n"});
  _config.project = writeProject("One", "");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(_config.project), nullptr);
  ASSERT_EQ(server().pluginInfo("Beta")->state, PhPluginState::Disabled);

  setEnabled({"Alpha"});

  EXPECT_TRUE(isActive("Beta"));
  EXPECT_TRUE(isActive("Alpha"));
  EXPECT_TRUE(server().pluginInfo("Beta")->enabled);
  EXPECT_EQ(server().pluginInfo("Beta")->neededBy,
            std::vector<std::string>{"Alpha"});
  EXPECT_TRUE(server().pluginInfo("Alpha")->neededBy.empty());
}

// What is alive may be made of its code, so it runs on until the project is
// opened again -- nothing of it alive then -- and goes. Turned on once more,
// it comes back as it was.
TEST_F(PluginSettings, OneTurnedOffGoesAsTheProjectOpensAgain) {
  writeBundle("Alpha", "A", {});
  _config.project = writeProject("One", "\"Alpha\"");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(_config.project), nullptr);
  ASSERT_TRUE(isActive("Alpha"));

  setEnabled({});
  EXPECT_TRUE(isActive("Alpha"));
  EXPECT_FALSE(server().pluginInfo("Alpha")->enabled);
  EXPECT_TRUE(server().pluginInfo("Alpha")->reopenRequired);
  EXPECT_FALSE(server().pluginInfo("Alpha")->restartRequired);
  // Until then nothing offers its types.
  const PhTypeInfo *thing = PhTypeRegistry::findType("TestPluginThing");
  ASSERT_NE(thing, nullptr);
  EXPECT_FALSE(PhTypeRegistry::isOffered(thing));
  settings().saveScope(PhSettingsScope::Project);

  std::vector<std::string> stopped;
  const auto connection = server().changed().connect(
      [&](const PhPluginsChangedEvent &event) { stopped = event.stopped; });
  ASSERT_NE(engine.openProject(_config.project), nullptr);
  server().changed().disconnect(connection);

  EXPECT_EQ(stopped, std::vector<std::string>{"Alpha"});
  EXPECT_FALSE(server().isLoaded("Alpha"));
  EXPECT_EQ(server().pluginInfo("Alpha")->state, PhPluginState::Disabled);
  EXPECT_FALSE(server().pluginInfo("Alpha")->reopenRequired);
  EXPECT_EQ(PhTypeRegistry::findType("TestPluginThing"), nullptr);
  EXPECT_EQ(count("A:fini"), 1);

  setEnabled({"Alpha"});
  EXPECT_TRUE(isActive("Alpha"));
  ASSERT_NE(PhTypeRegistry::findType("TestPluginThing"), nullptr);
  EXPECT_TRUE(
      PhTypeRegistry::isOffered(PhTypeRegistry::findType("TestPluginThing")));
  EXPECT_EQ(count("A:init"), 2);
}

// Before it goes, whoever holds anything of it hears so, its types still
// registered.
TEST_F(PluginSettings, OpeningAnotherProjectUnloadsWhatItDoesNotUse) {
  writeBundle("Alpha", "A", {});
  writeBundle("Beta", "D", {});
  const std::string one = writeProject("One", "\"Alpha\"");
  const std::string two = writeProject("Two", "\"Beta\"");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(one), nullptr);
  ASSERT_TRUE(isActive("Alpha"));
  ASSERT_FALSE(server().isLoaded("Beta"));

  PhPluginsStoppingEvent heard;
  bool registeredThen = false;
  const auto connection =
      server().stopping().connect([&](const PhPluginsStoppingEvent &event) {
        heard = event;
        registeredThen = PhTypeRegistry::findType("TestPluginThing") != nullptr;
      });
  ASSERT_NE(engine.openProject(two), nullptr);
  server().stopping().disconnect(connection);

  EXPECT_EQ(heard.plugins, std::vector<std::string>{"Alpha"});
  EXPECT_NE(std::ranges::find(heard.types, "TestPluginThing"),
            heard.types.end());
  EXPECT_TRUE(registeredThen);
  EXPECT_FALSE(server().isLoaded("Alpha"));
  EXPECT_TRUE(isActive("Beta"));
}

// A plugin that cannot leave the process (a scripting runtime) stays, and
// says the next start is what leaves it out.
TEST_F(PluginSettings, AResidentPluginStaysUntilTheNextStart) {
  writeBundle("Alpha", "A", {"resident = true\n"});
  const std::string one = writeProject("One", "\"Alpha\"");
  const std::string two = writeProject("Two", "");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(one), nullptr);
  ASSERT_TRUE(isActive("Alpha"));

  ASSERT_NE(engine.openProject(two), nullptr);
  EXPECT_TRUE(isActive("Alpha"));
  EXPECT_TRUE(server().pluginInfo("Alpha")->resident);
  EXPECT_FALSE(server().pluginInfo("Alpha")->reopenRequired);
  EXPECT_TRUE(server().pluginInfo("Alpha")->restartRequired);
  EXPECT_EQ(count("A:fini"), 0);
}

// Running on in a project that does not use it, it is set aside: its types are
// there to be found and nothing offers them, until a project uses it again.
TEST_F(PluginSettings, AResidentOneAProjectDoesNotUseIsSetAside) {
  writeBundle("Alpha", "A", {"resident = true\n"});
  const std::string one = writeProject("One", "\"Alpha\"");
  const std::string two = writeProject("Two", "");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(one), nullptr);
  PhTypeInfo *thing = PhTypeRegistry::findType("TestPluginThing");
  ASSERT_NE(thing, nullptr);
  ASSERT_TRUE(PhTypeRegistry::isOffered(thing));

  std::vector<std::string> setAside;
  const auto connection =
      server().changed().connect([&](const PhPluginsChangedEvent &event) {
        setAside = event.offeringChanged;
      });
  ASSERT_NE(engine.openProject(two), nullptr);

  EXPECT_EQ(setAside, std::vector<std::string>{"Alpha"});
  EXPECT_TRUE(server().isSetAside("Alpha"));
  EXPECT_EQ(PhTypeRegistry::findType("TestPluginThing"), thing);
  EXPECT_FALSE(PhTypeRegistry::isOffered(thing));
  const auto all = PhTypeRegistry::allTypes();
  EXPECT_EQ(std::ranges::find(all, thing), all.end());
  // A settings section of it is no longer offered either.
  EXPECT_FALSE(PhTypeRegistry::isOffered(
      PhTypeRegistry::findType("TestPluginSettings")));
  EXPECT_TRUE(PhTypeRegistry::isOffered(PhTypeRegistry::getType<PhSettings>()));

  setAside.clear();
  ASSERT_NE(engine.openProject(one), nullptr);
  server().changed().disconnect(connection);
  EXPECT_EQ(setAside, std::vector<std::string>{"Alpha"});
  EXPECT_FALSE(server().isSetAside("Alpha"));
  EXPECT_TRUE(PhTypeRegistry::isOffered(thing));
  EXPECT_EQ(count("A:fini"), 0);
}

// Naming one of its types makes nothing either, since a script or an agent
// names a type without having been offered it.
TEST_F(PluginSettings, NothingIsMadeByNameOfOneSetAside) {
  writeBundle("Alpha", "A", {"resident = true\n"});
  const std::string one = writeProject("One", "\"Alpha\"");
  const std::string two = writeProject("Two", "");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  auto &assets = engine.getSubsystem<PhAssetServer>();

  ASSERT_NE(engine.openProject(one), nullptr);
  PhNode3d node("N");
  EXPECT_NE(node.createNodeComponent("TestPluginComponent3d"), nullptr);
  PhAddComponentByTypeCommand before(&node, "TestPluginComponent3d");
  before.execute();
  EXPECT_EQ(node.componentCount(), 2u);
  before.undo();
  EXPECT_EQ(node.componentCount(), 1u);
  EXPECT_TRUE(
      assets.createAsset("TestPluginResource", "assets://Made.asset", "", ""));

  ASSERT_NE(engine.openProject(two), nullptr);
  ASSERT_NE(PhTypeRegistry::findType("TestPluginComponent3d"), nullptr);
  EXPECT_EQ(node.createNodeComponent("TestPluginComponent3d"), nullptr);
  PhAddComponentByTypeCommand refused(&node, "TestPluginComponent3d");
  refused.execute();
  EXPECT_EQ(node.componentCount(), 1u);
  EXPECT_FALSE(
      assets.createAsset("TestPluginResource", "assets://Made.asset", "", ""));
  EXPECT_FALSE(fs::exists(fs::path(two) / "assets" / "Made.asset"));
  // One made while it was in use goes back when that is done again.
  before.execute();
  EXPECT_EQ(node.componentCount(), 2u);

  ASSERT_NE(engine.openProject(one), nullptr);
  EXPECT_NE(node.createNodeComponent("TestPluginComponent3d"), nullptr);
  EXPECT_TRUE(
      assets.createAsset("TestPluginResource", "assets://Again.asset", "", ""));
}

// A project from before the list turned plugins off instead: until it is
// adopted, it runs as it did.
TEST_F(PluginSettings, ALegacyProjectRunsAllButWhatItTurnedOff) {
  writeBundle("Alpha", "A", {});
  writeBundle("Beta", "D", {});
  _config.project = writeProjectWith("Old", "disabled = [\"Beta\"]\n");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(_config.project), nullptr);

  EXPECT_TRUE(isActive("Alpha"));
  EXPECT_EQ(server().pluginInfo("Beta")->state, PhPluginState::Disabled);
  EXPECT_EQ(server().pluginInfo("Beta")->statusMessage, "turned off");
}

// Adopted, it lists what it is found to use -- here what its export settings
// name -- writes that down, and lets the rest go.
TEST_F(PluginSettings, AdoptingALegacyProjectListsWhatItUses) {
  writeBundle("Alpha", "A", {});
  writeBundle("Beta", "D", {});
  _config.project = writeProjectWith(
      "Old", "disabled = []\n[ExportSettings]\ninclude = [\"Alpha\"]\n");
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_NE(engine.openProject(_config.project), nullptr);
  ASSERT_TRUE(isActive("Beta"));

  EXPECT_TRUE(server().adoptLegacyProject());
  EXPECT_FALSE(server().adoptLegacyProject());

  const PhPluginSettings written = PhPluginSettings::of(_config.project);
  EXPECT_FALSE(written.isLegacy());
  EXPECT_EQ(written.enabled, std::vector<std::string>{"Alpha"});
  EXPECT_TRUE(isActive("Alpha"));
  EXPECT_FALSE(server().isLoaded("Beta"));
}

// Asked before a project opens: what it uses that is not here, and what those
// need.
TEST_F(PluginSettings, WhatAProjectUsesThatIsNotHereIsNamed) {
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Gamma\"\n"});
  const std::string project = writeProject("One", "\"Alpha\", \"Nope\"");
  std::ofstream(_user / "settings.toml")
      << "[LocalPluginSettings]\ndisabled = [\"Alpha\"]\n";
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));

  const auto missing = server().missingFor(project);
  const auto find = [&](const std::string &id) {
    return std::ranges::find(missing, id, &PhMissingPlugin::id);
  };
  ASSERT_EQ(missing.size(), 3u);
  ASSERT_NE(find("Nope"), missing.end());
  EXPECT_TRUE(find("Nope")->notInstalled);
  EXPECT_TRUE(find("Nope")->neededBy.empty());
  ASSERT_NE(find("Gamma"), missing.end());
  EXPECT_TRUE(find("Gamma")->notInstalled);
  EXPECT_EQ(find("Gamma")->neededBy, std::vector<std::string>{"Alpha"});
  ASSERT_NE(find("Alpha"), missing.end());
  EXPECT_FALSE(find("Alpha")->notInstalled);
  EXPECT_EQ(find("Alpha")->reason, "kept off on this machine");

  // A project from before the list does not say.
  EXPECT_TRUE(
      server().missingFor(writeProjectWith("Old", "disabled = []\n")).empty());
}

// Here, and not in a version the project takes: said before it opens, with
// whether another copy is the answer. It runs all the same.
TEST_F(PluginSettings, AVersionTheProjectDoesNotTakeIsNamed) {
  writeBundle("Alpha", "A", {"[[depends]]\nid = \"Beta\"\nversion = \"<3\"\n"});
  writeBundle("Beta", "D", {});
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  server().discoverPlugins(PH_TEST_PLUGIN_DIR);
  const auto project = [&](const std::string &name, const std::string &range,
                           const std::string &more = {}) {
    return writeProjectWith(name, "enabled = [\"Alpha\"" + more +
                                      "]\nformat = 1\n"
                                      "[PluginSettings.versions]\n" +
                                      range + "\n");
  };

  EXPECT_TRUE(
      server().missingFor(project("Fits", "Alpha = \">=1.0, <2\"")).empty());

  const std::string old = project("Old", "Alpha = \">=1.10\"");
  auto missing = server().missingFor(old);
  ASSERT_EQ(missing.size(), 1u);
  EXPECT_EQ(missing[0].id, "Alpha");
  EXPECT_EQ(missing[0].range, ">=1.10");
  EXPECT_TRUE(missing[0].outdated);
  EXPECT_FALSE(missing[0].notInstalled);
  EXPECT_EQ(missing[0].reason,
            "the project needs >=1.10, this machine has 1.0.0");
  ASSERT_NE(engine.openProject(old), nullptr);
  EXPECT_TRUE(isActive("Alpha"));

  // Not here at all: which versions would do. The application's own copy is
  // not one to install over.
  missing = server().missingFor(project(
      "Others", "Nope = \">=2\"\nTestB = \">=2\"", ", \"Nope\", \"TestB\""));
  ASSERT_EQ(missing.size(), 2u);
  EXPECT_EQ(missing[0].id, "Nope");
  EXPECT_TRUE(missing[0].notInstalled);
  EXPECT_EQ(missing[0].range, ">=2");
  EXPECT_EQ(missing[1].id, "TestB");
  EXPECT_FALSE(missing[1].outdated);
  EXPECT_NE(missing[1].reason.find("comes with the application"),
            std::string::npos);

  // Held to by the project and by a plugin that needs it: both, whether or not
  // the project lists it.
  EXPECT_EQ(server().missingFor(project("Unlisted", "Beta = \">=2\"")).size(),
            1u);
  missing =
      server().missingFor(project("Both", "Beta = \">=2\"", ", \"Beta\""));
  ASSERT_EQ(missing.size(), 1u);
  EXPECT_EQ(missing[0].id, "Beta");
  EXPECT_EQ(missing[0].range, ">=2, <3");
}

// Nothing of a project is loaded before it opens: the engine starts with those
// of the project this person was in, and opening another brings its own.
TEST_F(PluginSettings, AProjectBringsThePluginsItNeeds) {
  writeBundle("Alpha", "A", {});
  const std::string without = writeProject("Without", "");
  const std::string with = writeProject("With", "\"Alpha\"");
  std::ofstream(_user / "settings.toml")
      << "[RecentProjects]\nroots = ['" << without << "']\n";
  _config.lastProject = true;
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  EXPECT_FALSE(server().isLoaded("Alpha"));

  ASSERT_NE(engine.openProject(without), nullptr);
  EXPECT_FALSE(server().isLoaded("Alpha"));
  // No project is no reason to start anything.
  ASSERT_TRUE(engine.closeProject());
  engine.update();
  EXPECT_FALSE(server().isLoaded("Alpha"));

  ASSERT_NE(engine.openProject(with), nullptr);
  EXPECT_TRUE(isActive("Alpha"));
}

TEST_F(PluginSettings, ClearingAQuarantineTriesItAgainAtOnce) {
  writeBundle("Alpha", "A", {});
  std::ofstream(_user / "settings.toml")
      << "[LocalPluginSettings]\nquarantined = [\"Alpha\"]\n";
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));
  ASSERT_EQ(server().pluginInfo("Alpha")->state, PhPluginState::Disabled);

  PhSettingsServer::section<PhLocalPluginSettings>()->quarantined.clear();
  settings().notifyChanged(PhTypeRegistry::getType<PhLocalPluginSettings>(),
                           {});
  engine.update();
  EXPECT_TRUE(isActive("Alpha"));
}

// The file was read long before the plugin came with the section it speaks of,
// and is still there after the plugin went.
TEST_F(PluginSettings, ALateSectionHasWhatItsFileSays) {
  writeBundle("Alpha", "A", {});
  std::ofstream(_user / "settings.toml")
      << "[LocalPluginSettings]\ndisabled = [\"Alpha\"]\n"
      << "[TestPluginSettings]\nquality = 7\n";
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(_config));

  PhSettingsServer::section<PhLocalPluginSettings>()->disabled.clear();
  settings().notifyChanged(PhTypeRegistry::getType<PhLocalPluginSettings>(),
                           {});
  engine.update();

  PhTypeInfo *type = PhTypeRegistry::findType("TestPluginSettings");
  ASSERT_NE(type, nullptr);
  void *section = settings().findSection(type);
  ASSERT_NE(section, nullptr);
  EXPECT_EQ(type->getPropertyValue(section, "quality").toInt32(), 7);
  type->setPropertyValue(section, "quality", 8);

  const auto stored = [&] {
    settings().saveScope(PhSettingsScope::User);
    std::ifstream file(_user / "settings.toml");
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  EXPECT_NE(stored().find("quality = 8"), std::string::npos);
  EXPECT_EQ(stored().find("quality = 7"), std::string::npos);

  server().unloadPlugin("Alpha");
  EXPECT_EQ(PhTypeRegistry::findType("TestPluginSettings"), nullptr);
  EXPECT_NE(stored().find("quality = 8"), std::string::npos);
}

// --- Recovery ---------------------------------------------------------------
//
// The switches that answer to nothing else. A build whose plugin crashes on
// load has to remain startable, or the plugin system has taken the editor with
// it.

TEST_F(PluginLifecycle, SafeModeLoadsNothing) {
  PhEngineConfig config;
  config.safeMode = true;
  PhPluginServer server(config);
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_EQ(server.loadedPluginCount(), 0u);
  ASSERT_FALSE(server.plugins().empty());
  for (const auto &info : server.plugins()) {
    EXPECT_EQ(info.state, PhPluginState::Disabled);
    EXPECT_EQ(info.statusMessage, "safe mode");
  }
}

TEST_F(PluginLifecycle, NamedPluginsCanBeKeptOut) {
  // Through the variable, as a person rescuing a build would say it.
  PhEnvironment::set("PH_DISABLE_PLUGINS", "TestA, TestC");
  PhPluginServer server(PhEngineConfig::fromEnvironment());
  PhEnvironment::unset("PH_DISABLE_PLUGINS");
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_FALSE(server.isLoaded("TestA"));
  EXPECT_TRUE(server.isLoaded("TestB"));
  EXPECT_EQ(server.pluginInfo("TestA")->state, PhPluginState::Disabled);
  // Spaces around a name are the obvious way to type this.
  EXPECT_EQ(server.pluginInfo("TestC")->state, PhPluginState::Disabled);
}

// One marker is not evidence about the plugin: a process killed during startup
// leaves one for whatever happened to be loading. The plugin gets another go.
TEST_F(PluginLifecycle, OneInterruptedLoadIsForgiven) {
  const auto markers =
      fs::path(PhFilePath::resolve("cache://plugins/loading")) / DeadPid;
  fs::create_directories(markers);
  {
    std::ofstream(markers / "TestA") << "TestA";
  }

  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_TRUE(server.isLoaded("TestA"));
  EXPECT_FALSE(fs::exists(markers / "TestA"));
  // Loading cleanly clears the suspicion, so the next interruption starts over.
  EXPECT_FALSE(fs::exists(
      fs::path(PhFilePath::resolve("cache://plugins/suspect")) / "TestA"));
}

// Twice running is evidence about the plugin, and it is held back with the
// reason -- the one failure nothing of ours can report on its own, because
// nothing of ours runs after the process dies.
TEST_F(PluginLifecycle, APluginThatFailsToLoadTwiceIsHeldBack) {
  const auto markers =
      fs::path(PhFilePath::resolve("cache://plugins/loading")) / DeadPid;
  const auto suspects =
      fs::path(PhFilePath::resolve("cache://plugins/suspect"));
  fs::create_directories(markers);
  fs::create_directories(suspects);
  {
    std::ofstream(suspects / "TestA") << "TestA";
  }
  {
    std::ofstream(markers / "TestA") << "TestA";
  }

  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_FALSE(server.isLoaded("TestA"));
  EXPECT_EQ(server.pluginInfo("TestA")->state, PhPluginState::Disabled);
  EXPECT_NE(server.pluginInfo("TestA")->statusMessage.find("finish loading"),
            std::string::npos);
  // The others are unaffected, and both records are consumed.
  EXPECT_TRUE(server.isLoaded("TestB"));
  EXPECT_FALSE(fs::exists(markers / "TestA"));
  EXPECT_FALSE(fs::exists(suspects / "TestA"));
}

// The cache is shared by every engine this account runs, so a marker can
// belong to a process that is mapping that plugin *right now* -- a parallel
// test run maps the same plugins at the same moment. Reading one as evidence
// hands a strike to a plugin that is loading perfectly well, and two of those
// in a row hold it back for good.
TEST_F(PluginLifecycle, AMarkerFromALiveRunIsNotEvidence) {
  const auto live = fs::path(PhFilePath::resolve("cache://plugins/loading")) /
                    std::to_string(currentPid());
  fs::create_directories(live);
  {
    std::ofstream(live / "Ghost") << "Ghost";
  }

  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  // That run is still going, so its markers are left alone and nothing is
  // held against what they name.
  EXPECT_TRUE(fs::exists(live / "Ghost"));
  EXPECT_FALSE(fs::exists(
      fs::path(PhFilePath::resolve("cache://plugins/suspect")) / "Ghost"));
  EXPECT_TRUE(server.isLoaded("TestA"));
}

// A load that merely fails is not a crash: it must not poison the next run.
TEST_F(PluginLifecycle, RefusedPluginsLeaveNoMarkerBehind) {
  const auto markers = fs::path(PhFilePath::resolve("cache://plugins/loading"));
  std::error_code error;
  fs::remove_all(markers, error);

  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  // TestC is refused for its ABI, TestB fails initialize(); neither is a crash.
  // Nothing of this run is left anywhere under the marker tree.
  for (const auto &entry : fs::recursive_directory_iterator(markers, error))
    EXPECT_TRUE(entry.is_directory(error)) << entry.path().string();
}

// The map has to answer for plugins that are *not* loaded: a scene referring to
// a type nobody registered is exactly when someone needs to be told which
// plugin is missing.
TEST_F(PluginDependencies, TypeOwnershipSurvivesThePluginBeingGone) {
  const auto memory = fs::path(PhFilePath::resolve("cache://plugins"));
  fs::create_directories(memory);
  {
    std::ofstream file(memory / "types.toml");
    file << "[types]\nPhMadeUpType = \"Alpha\"\n";
  }

  writeBundle("Alpha", "A", {});
  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());

  // Nothing registers it, so this can only come from what an earlier run
  // remembered.
  EXPECT_EQ(server.pluginForType("PhMadeUpType"), "Alpha");
  EXPECT_TRUE(server.pluginForType("PhStillUnknown").empty());
}

TEST_F(PluginDependencies, WhatEarlierRunsSawIsKept) {
  const auto memory =
      fs::path(PhFilePath::resolve("cache://plugins")) / "types.toml";
  fs::create_directories(memory.parent_path());
  {
    std::ofstream file(memory);
    file << "[types]\nPhOldType = \"Gone\"\n";
  }

  writeBundle("Alpha", "A", {});
  {
    PhPluginServer server;
    server.loadPluginsFromDirectory(_root.string());
  }

  // A plugin absent today keeps its entry -- dropping it would lose the only
  // record of what it provided.
  std::ifstream file(memory);
  const std::string text((std::istreambuf_iterator<char>(file)),
                         std::istreambuf_iterator<char>());
  EXPECT_NE(text.find("PhOldType"), std::string::npos);
  EXPECT_NE(text.find("Gone"), std::string::npos);
}

// Licences reach PhPluginInfo, which is what the About dialog reads. Worth a
// test because the path is long: a conan package -> the bundle script -> the
// staged manifest -> the parser -> the DTO.
TEST_F(PluginDependencies, DeclaredLicensesReachThePluginInfo) {
  writeBundle("Alpha", "A",
              {"[[license]]\nname = \"zlib\"\nspdx = \"Zlib\"\n"
               "file = \"licenses/third_party/zlib/LICENSE\"\n"});

  PhPluginServer server;
  server.loadPluginsFromDirectory(_root.string());

  const auto *info = server.pluginInfo("Alpha");
  ASSERT_NE(info, nullptr);
  ASSERT_EQ(info->licenses.size(), 1u);
  EXPECT_EQ(info->licenses[0].name, "zlib");
  EXPECT_EQ(info->licenses[0].spdx, "Zlib");
  EXPECT_EQ(info->licenses[0].file, "licenses/third_party/zlib/LICENSE");
}

// What a server is handed by name is whoever's scope was open, so an export
// can tell which plugin brought "jolt". Outside a scope it is the engine's.
TEST(PhProvided, ANameIsOwnedByThePluginThatRegisteredIt) {
  {
    PhProvided::Scope scope("TestPhysics");
    PhProvided::note("test-physics", "springy");
    PhProvided::Scope inner("TestFaces");
    PhProvided::note("test-face", "squint");
  }
  PhProvided::note("test-physics", "builtin");

  EXPECT_EQ(PhProvided::ownerOf("test-physics", "springy"), "TestPhysics");
  EXPECT_EQ(PhProvided::ownerOf("test-face", "squint"), "TestFaces");
  EXPECT_TRUE(PhProvided::isKnown("test-physics", "builtin"));
  EXPECT_EQ(PhProvided::ownerOf("test-physics", "builtin"), "");
  // A name in one kind says nothing about another.
  EXPECT_FALSE(PhProvided::isKnown("test-face", "springy"));
  EXPECT_EQ(PhProvided::ownersOf("test-physics"),
            std::vector<std::string>{"TestPhysics"});

  EXPECT_EQ(PhProvided::defaultOf("test-physics"), "");
  PhProvided::setDefault("test-physics", [] { return std::string("springy"); });
  EXPECT_EQ(PhProvided::defaultOf("test-physics"), "springy");
  PhProvided::setDefault("test-physics", {});
  EXPECT_EQ(PhProvided::defaultOf("test-physics"), "");
}

// --- Installing a .phplugin --------------------------------------------------

namespace {

// A zip holding `entries`: archive name -> file on disk, or contents when the
// name starts with '=' (name after it).
void writeZip(const fs::path &zip,
              const std::vector<std::pair<std::string, std::string>> &entries) {
  mz_zip_archive writer{};
  ASSERT_TRUE(mz_zip_writer_init_file(&writer, zip.string().c_str(), 0));
  for (const auto &[name, source] : entries) {
    if (name.starts_with('='))
      ASSERT_TRUE(mz_zip_writer_add_mem(&writer, name.substr(1).c_str(),
                                        source.data(), source.size(),
                                        MZ_DEFAULT_COMPRESSION));
    else
      ASSERT_TRUE(mz_zip_writer_add_file(&writer, name.c_str(), source.c_str(),
                                         nullptr, 0, MZ_DEFAULT_COMPRESSION));
  }
  ASSERT_TRUE(mz_zip_writer_finalize_archive(&writer));
  mz_zip_writer_end(&writer);
}

// miniz will not write a name that climbs out or starts with '/', so those
// archives are written with a harmless name of the same length and patched.
void patchZip(const fs::path &zip, const std::string &from,
              const std::string &to) {
  std::string bytes;
  {
    std::ifstream in(zip, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(in), {});
  }
  for (size_t at = bytes.find(from); at != std::string::npos;
       at = bytes.find(from, at + to.size()))
    bytes.replace(at, from.size(), to);
  std::ofstream(zip, std::ios::binary | std::ios::trunc) << bytes;
}

// The built TestA bundle, zipped as tools/plugin/package.py zips one.
void zipBundle(const fs::path &zip, const fs::path &bundle,
               const std::string &id) {
  std::vector<std::pair<std::string, std::string>> entries;
  for (const auto &entry : fs::recursive_directory_iterator(bundle))
    if (entry.is_regular_file())
      entries.emplace_back(
          id + "/" + fs::relative(entry.path(), bundle).generic_string(),
          entry.path().string());
  writeZip(zip, entries);
}

class PluginInstall : public PluginLifecycle {
protected:
  void SetUp() override {
    PluginLifecycle::SetUp();
    _user = testPath(("phantom-user-" + uniqueName()).c_str());
    fs::create_directories(_user);
    PhFilePath::setUserRoot(_user);
    _archive = _user / "TestA.phplugin";
    zipBundle(_archive, fs::path(PH_TEST_PLUGIN_DIR) / "TestA", "TestA");
  }
  void TearDown() override {
    std::error_code error;
    fs::remove_all(_user, error);
    PluginLifecycle::TearDown();
  }

  fs::path _user;
  fs::path _archive;
};

} // namespace

TEST_F(PluginInstall, AnArchiveIsUnpackedIntoTheUsersPluginsAndRuns) {
  PhPluginServer server;
  const PhPluginInstall result = server.install(_archive.string());

  EXPECT_TRUE(result.succeeded) << result.message;
  EXPECT_FALSE(result.restartRequired);
  EXPECT_EQ(result.id, "TestA");
  EXPECT_TRUE(fs::exists(_user / "plugins" / "TestA" / "plugin.toml"));
  EXPECT_TRUE(server.isLoaded("TestA"));
  EXPECT_EQ(count("A:init"), 1);
  // Nothing of the unpacking is left beside the bundles.
  EXPECT_FALSE(fs::exists(_user / "plugins" / ".installing"));
}

// A mapped library cannot be replaced (Windows will not even delete it): the
// new copy waits, and the next start puts it in place before discovery.
TEST_F(PluginInstall, ARunningCopyIsReplacedOnTheNextStart) {
  PhPluginServer server;
  ASSERT_TRUE(server.install(_archive.string()).succeeded);

  const PhPluginInstall again = server.install(_archive.string());
  EXPECT_TRUE(again.succeeded) << again.message;
  EXPECT_TRUE(again.restartRequired);
  EXPECT_TRUE(fs::exists(_user / "plugins" / ".pending" / "TestA"));

  // A project that needs another version is told so, rather than offered yet
  // another copy.
  const fs::path project = _user / "project";
  fs::create_directories(project);
  std::ofstream(project / "settings.toml")
      << "[PluginSettings]\nenabled = [\"TestA\"]\nformat = 1\n"
         "[PluginSettings.versions]\nTestA = \">=2\"\n";
  const auto missing = server.missingFor(project.string());
  ASSERT_EQ(missing.size(), 1u);
  EXPECT_FALSE(missing[0].outdated);
  EXPECT_NE(missing[0].reason.find("on the next start"), std::string::npos)
      << missing[0].reason;

  server.finalize();
  PhPluginServer next;
  next.applyPendingInstalls();
  EXPECT_FALSE(fs::exists(_user / "plugins" / ".pending"));
  EXPECT_TRUE(fs::exists(_user / "plugins" / "TestA" / "plugin.toml"));
}

// The application's own copy is found first and is the one that loads: an
// installed one would sit there unused.
TEST_F(PluginInstall, APluginTheApplicationShipsIsNotInstalledOver) {
  PhPluginServer server;
  server.discoverPlugins(PH_TEST_PLUGIN_DIR);

  const PhPluginInstall result = server.install(_archive.string());
  EXPECT_FALSE(result.succeeded);
  EXPECT_NE(result.message.find("comes with the application"),
            std::string::npos)
      << result.message;
  EXPECT_FALSE(fs::exists(_user / "plugins" / "TestA"));
}

TEST_F(PluginInstall, APluginForAnotherPlatformIsRefused) {
  const fs::path zip = _user / "Other.phplugin";
  writeZip(zip, {{"=Other/plugin.toml",
                  "[plugin]\nid = \"Other\"\nversion = \"1.0.0\"\n"
                  "api = \"1\"\n\n[[library]]\nplatform = \"amiga-m68k\"\n"
                  "module = \"bin/amiga-m68k/Other.so\"\n"}});

  PhPluginServer server;
  const PhPluginInstall result = server.install(zip.string());
  EXPECT_FALSE(result.succeeded);
  EXPECT_NE(result.message.find(PH_TEST_PLATFORM_TAG), std::string::npos)
      << result.message;
  EXPECT_FALSE(fs::exists(_user / "plugins" / "Other"));
}

// Unpacking runs before anything has said the plugin is wanted: nothing may
// land outside its one folder.
TEST_F(PluginInstall, AnArchiveThatReachesOutsideItsFolderIsRefused) {
  const fs::path into = _user / "into";
  std::string error;

  const fs::path climbing = _user / "climbing.phplugin";
  writeZip(climbing, {{"=Evil/plugin.toml", "x"}, {"=Evil/QQ/QQ/evil", "x"}});
  patchZip(climbing, "QQ/QQ", "../..");
  EXPECT_EQ(phUnpackPluginArchive(climbing, into, error), "");
  EXPECT_FALSE(error.empty());

  const fs::path absolute = _user / "absolute.phplugin";
  writeZip(absolute, {{"=Qetc/evil", "x"}});
  patchZip(absolute, "Qetc/", "/etc/");
  EXPECT_EQ(phUnpackPluginArchive(absolute, into, error), "");
  EXPECT_NE(error.find("outside"), std::string::npos) << error;

  const fs::path two = _user / "two.phplugin";
  writeZip(two, {{"=A/plugin.toml", "x"}, {"=B/plugin.toml", "x"}});
  EXPECT_EQ(phUnpackPluginArchive(two, into, error), "");
  EXPECT_NE(error.find("more than one folder"), std::string::npos) << error;

  EXPECT_FALSE(fs::exists(into));
  EXPECT_FALSE(fs::exists(_user / "evil"));
}

// --- Plugins the release lists -----------------------------------------------

namespace {

std::string readAll(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

std::string sha256Hex(const std::string &bytes) {
  return phHexEncode(phSha256(bytes));
}

// A release as GitHub serves one: the list, and each file behind a redirect to
// where it is stored.
class ReleasedPlugins : public PluginInstall {
protected:
  void SetUp() override {
    PluginInstall::SetUp();
    _bytes = readAll(_archive);
    _server.get("/plugins.json", [this](const PhHttpServer::Request &,
                                        PhHttpServer::Reply &reply) {
      reply.set(200, index(), "application/json");
    });
    _server.get("/download/TestA.phplugin", [this](
                                                const PhHttpServer::Request &,
                                                PhHttpServer::Reply &reply) {
      reply.status = 302;
      reply.headers.emplace_back("Location", base() + "/stored/TestA.phplugin");
    });
    _server.get("/stored/TestA.phplugin", [this](const PhHttpServer::Request &,
                                                 PhHttpServer::Reply &reply) {
      reply.set(200, _bytes, "application/octet-stream");
    });
    ASSERT_TRUE(_server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  }
  void TearDown() override {
    _server.stop();
    PluginInstall::TearDown();
  }

  std::string base() const {
    return "http://127.0.0.1:" + std::to_string(_server.port());
  }

  std::string index() const {
    return std::format(R"({{"tag": "nightly", "commit": "{}", "plugins": [
      {{"id": "TestA", "name": "Test A", "version": "1.0.0",
        "platforms": ["{}"], "url": "{}/download/TestA.phplugin",
        "size": {}, "sha256": "{}"}},
      {{"id": "Elsewhere", "name": "Elsewhere", "platforms": ["amiga-m68k"],
        "url": "{}/download/Elsewhere.phplugin", "size": 1, "sha256": "00"}}
    ]}})",
                       _commit, PH_TEST_PLATFORM_TAG, base(), _bytes.size(),
                       _sha256.empty() ? sha256Hex(_bytes) : _sha256, base());
  }

  PhHttpServer _server;
  std::string _bytes;
  std::string _commit = PhVersion::commit();
  std::string _sha256;
};

} // namespace

TEST_F(ReleasedPlugins, OneIsListedDownloadedCheckedAndInstalled) {
  const PhPluginCatalog catalog =
      phFetchPluginCatalog(base() + "/plugins.json");
  ASSERT_TRUE(catalog.succeeded) << catalog.message;
  EXPECT_TRUE(catalog.sameBuild);
  // Only what runs here.
  ASSERT_EQ(catalog.plugins.size(), 1u);
  EXPECT_EQ(catalog.plugins[0].id, "TestA");

  std::string error;
  int64_t heard = 0;
  const fs::path file =
      phDownloadPluginOffer(catalog.plugins[0], _user / "downloads", error,
                            [&](int64_t received, int64_t) {
                              heard = received;
                              return true;
                            });
  ASSERT_FALSE(file.empty()) << error;
  EXPECT_EQ(heard, static_cast<int64_t>(_bytes.size()));

  PhPluginServer server;
  const PhPluginInstall result = server.install(file.string());
  EXPECT_TRUE(result.succeeded) << result.message;
  EXPECT_TRUE(server.isLoaded("TestA"));
}

TEST_F(ReleasedPlugins, AFileThatIsNotTheOneListedIsThrownAway) {
  _sha256 = std::string(64, '0');
  const PhPluginCatalog catalog =
      phFetchPluginCatalog(base() + "/plugins.json");
  ASSERT_EQ(catalog.plugins.size(), 1u);

  std::string error;
  const fs::path file =
      phDownloadPluginOffer(catalog.plugins[0], _user / "downloads", error);
  EXPECT_TRUE(file.empty());
  EXPECT_NE(error.find("SHA-256"), std::string::npos) << error;
  EXPECT_TRUE(fs::is_empty(_user / "downloads"));
}

// A nightly's plugins are built against that night's engine.
TEST_F(ReleasedPlugins, PluginsOfAnotherBuildAreFlagged) {
  _commit = "0123456789abcdef0123456789abcdef01234567";
  const PhPluginCatalog catalog =
      phFetchPluginCatalog(base() + "/plugins.json");
  ASSERT_TRUE(catalog.succeeded) << catalog.message;
  if (PhVersion::commit() == "unknown")
    GTEST_SKIP() << "this build does not know its commit";
  EXPECT_FALSE(catalog.sameBuild);
  EXPECT_NE(catalog.message.find("update the application"), std::string::npos)
      << catalog.message;
}
