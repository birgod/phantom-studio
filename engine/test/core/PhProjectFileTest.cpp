// phantom.toml round trip (PhProject). It holds only what has to be readable
// before any subsystem exists; everything else a project carries is settings.

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginSettings.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhPrimitiveMeshResources.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

class PhProjectFileTest : public ::testing::Test {
protected:
  // A project opens in a started engine: opening one loads its settings,
  // scans its assets and describes its scripts.
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    _dir = fs::temp_directory_path() /
           ("ph-project-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(_dir / "assets");
  }

  void TearDown() override {
    PhEngine::instance().closeProject();
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  std::string tomlPath() const { return (_dir / "phantom.toml").string(); }

  std::string readAll() const {
    std::ifstream in(tomlPath());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
  }

  fs::path _dir;
};

TEST_F(PhProjectFileTest, CreatesAReadableProject) {
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));

  const std::string text = readAll();
  EXPECT_NE(text.find("Rehearsal"), std::string::npos);
  EXPECT_NE(text.find("assets"), std::string::npos);

  const PhProject *project = PhEngine::instance().openProject(tomlPath());
  ASSERT_NE(project, nullptr);
  EXPECT_EQ(project->name(), "Rehearsal");
  EXPECT_EQ(project->root(), PhFilePath::toUtf8(fs::absolute(_dir)));
  EXPECT_EQ(project->assetsRoot(),
            PhFilePath::toUtf8(fs::absolute(_dir) / "assets"));
  // The folder names the project as well as its file does.
  ASSERT_NE(PhEngine::instance().openProject(_dir.string()), nullptr);
}

// What is this machine's stays out of version control from the start: the
// editor's session, generated stubs and script builds under .phantom.
TEST_F(PhProjectFileTest, ANewProjectIgnoresWhatIsThisMachines) {
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  std::ifstream in(_dir / ".gitignore");
  ASSERT_TRUE(in.is_open());
  std::ostringstream text;
  text << in.rdbuf();
  EXPECT_NE(text.str().find("/.phantom/"), std::string::npos);
  // The project itself is shared.
  EXPECT_EQ(text.str().find("phantom.toml"), std::string::npos);
  EXPECT_EQ(text.str().find("settings.toml"), std::string::npos);
}

// A new project uses no plugin until it says so; it says it in a list, which
// is what another machine reads to know what it needs. A copy keeps the list
// it had.
TEST_F(PhProjectFileTest, ANewProjectListsThePluginsItUses) {
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  const PhPluginSettings made = PhPluginSettings::of(_dir.string());
  EXPECT_FALSE(made.isLegacy());
  EXPECT_TRUE(made.enabled.empty());

  PhPluginSettings listed = made;
  listed.enabled = {"Somebody"};
  ASSERT_TRUE(PhPluginSettings::write(_dir.string(), listed));
  const fs::path copy = _dir.parent_path() / (_dir.filename().string() + "-c");
  ASSERT_TRUE(PhProject::createFrom(copy.string(), "Copy", _dir.string()));
  EXPECT_EQ(PhPluginSettings::of(copy.string()).enabled,
            std::vector<std::string>{"Somebody"});
  std::error_code ec;
  fs::remove_all(copy, ec);
}

// A project made inside a repository keeps the repository's .gitignore.
TEST_F(PhProjectFileTest, AnExistingGitIgnoreIsKept) {
  {
    std::ofstream out(_dir / ".gitignore");
    out << "build/\n";
  }
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  std::ifstream in(_dir / ".gitignore");
  std::ostringstream text;
  text << in.rdbuf();
  EXPECT_EQ(text.str(), "build/\n");
}

TEST_F(PhProjectFileTest, LoadingFailsWithoutAProjectFile) {
  EXPECT_EQ(PhEngine::instance().openProject((_dir / "absent.toml").string()),
            nullptr);
}

TEST_F(PhProjectFileTest, KeepsTheDefaultsWhenTheFileOmitsThem) {
  {
    std::ofstream out(tomlPath());
    out << "[phantom]\n"; // no name, no [paths]
  }

  const PhProject *project = PhEngine::instance().openProject(tomlPath());
  ASSERT_NE(project, nullptr);
  EXPECT_EQ(project->name(), "MyProject")
      << "an incomplete project file must still open, on defaults";
}

// Who opens or closes a project is told before it goes, while it is still
// there to be written down, and after the next one is open.
TEST_F(PhProjectFileTest, SwitchingProjectsIsToldOnBothSides) {
  auto &engine = PhEngine::instance();
  const fs::path first = _dir / "First";
  const fs::path second = _dir / "Second";
  ASSERT_TRUE(PhProject::create(first.string(), "First"));
  ASSERT_TRUE(PhProject::create(second.string(), "Second"));
  ASSERT_NE(engine.openProject(first.string()), nullptr);

  std::vector<std::string> told;
  const auto closing =
      engine.projectClosing().connect([&](const PhProjectEvent &event) {
        // Still open: what is open in it can be written into it.
        ASSERT_NE(engine.project(), nullptr);
        EXPECT_EQ(engine.project()->name(), event.name);
        told.push_back("closing " + event.name);
      });
  const auto opened =
      engine.projectOpened().connect([&](const PhProjectEvent &event) {
        EXPECT_EQ(engine.project()->root(), event.root);
        told.push_back("opened " + event.name);
      });
  ASSERT_NE(engine.openProject(second.string()), nullptr);
  EXPECT_TRUE(engine.closeProject());
  EXPECT_EQ(engine.project(), nullptr);
  EXPECT_FALSE(engine.closeProject()) << "none is open";
  engine.projectClosing().disconnect(closing);
  engine.projectOpened().disconnect(opened);

  EXPECT_EQ(told, (std::vector<std::string>{"closing First", "opened Second",
                                            "closing Second"}));
}

// A project's scenes are its own: they close with it, whoever closes it.
TEST_F(PhProjectFileTest, ScenesCloseWithTheirProject) {
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  ASSERT_NE(engine.openProject(_dir.string()), nullptr);
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const std::string path = PhFilePath::toUtf8(_dir / "assets" / "Stage.asset");
  ASSERT_TRUE(assets.createAsset("Scene3d", path));
  ASSERT_FALSE(scenes.openSceneAsset(path).empty());

  ASSERT_TRUE(engine.closeProject());
  EXPECT_EQ(scenes.sceneCount(), 0u);
}

// What closing would lose is refused, saved or dropped, as the caller says --
// a remote tool cannot be asked in a dialog.
TEST_F(PhProjectFileTest, UnsavedChangesAreRefusedSavedOrDropped) {
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  ASSERT_NE(engine.openProject(_dir.string()), nullptr);
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const std::string path = PhFilePath::toUtf8(_dir / "assets" / "Stage.asset");
  ASSERT_TRUE(assets.createAsset("Scene3d", path));
  const auto edit = [&] {
    const std::string sceneId = scenes.openSceneAsset(path);
    scenes.findRuntimeForSceneId(sceneId)->runTaskSync(
        [](PhScene &scene) { scene.setFrameRate(PhFrameRate::Fps_30); });
  };

  edit();
  EXPECT_TRUE(engine.hasUnsavedChanges());
  EXPECT_THROW(engine.closeProject(PhUnsavedChanges::Refuse),
               std::runtime_error);
  EXPECT_NE(engine.project(), nullptr) << "refused: nothing closed";
  EXPECT_TRUE(scenes.isSceneModified(path)) << "and the edit is still there";

  ASSERT_TRUE(engine.closeProject(PhUnsavedChanges::Save));
  ASSERT_NE(engine.openProject(_dir.string(), PhUnsavedChanges::Refuse),
            nullptr);
  EXPECT_FALSE(engine.hasUnsavedChanges());
  const std::string sceneId = scenes.openSceneAsset(path);
  PhFrameRate saved = PhFrameRate::Fps_60;
  scenes.findRuntimeForSceneId(sceneId)->runTaskSync(
      [&](PhScene &scene) { saved = scene.frameRate(); });
  EXPECT_EQ(saved, PhFrameRate::Fps_30) << "Save wrote the edit";
}

// A folder that holds a project is not made into another one over it.
TEST_F(PhProjectFileTest, AProjectIsNotMadeOverAnother) {
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  std::string error;
  EXPECT_FALSE(PhProject::create(_dir.string(), "Again", {}, &error));
  EXPECT_NE(error.find("already holds a project"), std::string::npos);
  EXPECT_NE(readAll().find("Rehearsal"), std::string::npos);
  EXPECT_THROW(PhEngine::instance().createProject(_dir.string(), "Again", ""),
               std::runtime_error);
}

TEST_F(PhProjectFileTest, AnUnknownTemplateIsNamed) {
  std::string error;
  EXPECT_FALSE(
      PhProject::create(_dir.string(), "Rehearsal", "no-such", &error));
  EXPECT_NE(error.find("no-such"), std::string::npos);
  EXPECT_FALSE(fs::exists(_dir / "phantom.toml"));
}

// A copy (Save As) takes the project's files under its new name, and leaves
// what was only that machine's behind.
TEST_F(PhProjectFileTest, ACopyLeavesThisMachinesFilesBehind) {
  const fs::path source = _dir / "Source";
  ASSERT_TRUE(PhProject::create(source.string(), "Source"));
  fs::create_directories(source / ".phantom");
  std::ofstream(source / ".phantom" / "session.toml") << "x = 1\n";
  std::ofstream(source / "assets" / "notes.txt") << "cue 12\n";

  const fs::path copy = _dir / "Copy";
  ASSERT_TRUE(PhProject::createFrom(copy.string(), "Copy", source.string()));
  EXPECT_TRUE(fs::exists(copy / "assets" / "notes.txt"));
  EXPECT_FALSE(fs::exists(copy / ".phantom"));
  const PhProject *project = PhEngine::instance().openProject(copy.string());
  ASSERT_NE(project, nullptr);
  EXPECT_EQ(project->name(), "Copy");

  std::string error;
  EXPECT_FALSE(PhProject::createFrom((source / "Inner").string(), "Inner",
                                     source.string(), &error));
  EXPECT_NE(error.find("inside itself"), std::string::npos);
}

// Every template the build ships makes a project that opens, and the empty
// project is always first.
TEST_F(PhProjectFileTest, EveryTemplateMakesAProjectThatOpens) {
  auto &engine = PhEngine::instance();
  const auto templates = engine.projectTemplates();
  ASSERT_FALSE(templates.empty());
  EXPECT_TRUE(templates.front().id.empty());
  for (const PhProjectTemplate &item : templates) {
    const fs::path folder =
        _dir / ("from-" + (item.id.empty() ? std::string("empty") : item.id));
    const std::string root =
        engine.createProject(folder.string(), item.name, item.id);
    EXPECT_FALSE(fs::exists(folder / "template.toml")) << item.id;
    const PhProject *project = engine.openProject(root);
    ASSERT_NE(project, nullptr) << item.id;
    EXPECT_EQ(project->name(), item.name);
    // Its scenes open: a template is checked for what a person sees first.
    auto &assets = engine.getSubsystem<PhAssetServer>();
    for (const auto &entry : fs::recursive_directory_iterator(folder)) {
      if (entry.path().extension() != ".asset")
        continue;
      const PhAsset *asset =
          assets.findByPath(PhFilePath::toUtf8(entry.path()));
      const PhTypeInfo *type =
          asset ? PhTypeRegistry::findType(asset->typeName) : nullptr;
      if (!type || !type->isDerivedFrom(PhTypeRegistry::getType<PhScene>()))
        continue;
      EXPECT_FALSE(engine.getSubsystem<PhSceneServer>()
                       .openSceneAsset(PhFilePath::toUtf8(entry.path()))
                       .empty())
          << item.id << ": " << entry.path();
    }
  }
}

TEST_F(PhProjectFileTest, RecentProjectsAreLatestFirst) {
  const fs::path first = _dir / "First";
  const fs::path second = _dir / "Second";
  ASSERT_TRUE(PhProject::create(first.string(), "First"));
  ASSERT_TRUE(PhProject::create(second.string(), "Second"));
  ASSERT_TRUE(PhRecentProjects::remember(first.string()));
  ASSERT_TRUE(PhRecentProjects::remember((second / "").string()));
  ASSERT_TRUE(PhRecentProjects::remember(first.string()));

  auto recent = PhEngine::instance().recentProjects();
  ASSERT_GE(recent.size(), 2u);
  EXPECT_EQ(recent[0].name, "First");
  EXPECT_EQ(recent[1].name, "Second") << "the same folder however written";
  EXPECT_TRUE(recent[0].exists);

  fs::remove_all(second);
  recent = PhEngine::instance().recentProjects();
  EXPECT_FALSE(recent[1].exists);
  EXPECT_EQ(recent[1].name, "Second") << "named by its folder once gone";

  EXPECT_TRUE(PhRecentProjects::forget(second.string()));
  EXPECT_TRUE(PhRecentProjects::forget(first.string()));
}

// A closed project's resources go with it. A reference resolves from the
// cache before it asks for the asset, so one kept was handed out again as it
// was left: an edit Discard dropped came back, an edit after reopening was
// never counted as unsaved, and a project copied from it (same ids) showed
// the first one's.
TEST_F(PhProjectFileTest, AClosedProjectsResourcesDoNotComeBack) {
  auto &engine = PhEngine::instance();
  auto &assets = engine.getSubsystem<PhAssetServer>();
  const fs::path first = _dir / "First";
  ASSERT_TRUE(PhProject::create(first.string(), "First"));
  ASSERT_NE(engine.openProject(first.string()), nullptr);
  const std::string box = PhFilePath::toUtf8(first / "assets" / "Box.asset");
  ASSERT_TRUE(assets.createAsset("BoxMesh3dResource", box));
  const std::string id = assets.findByPath(box)->id;
  const auto resolved = [&] {
    // The resolver hands the resource back as the PhResource it caches. A
    // mesh loads on a worker, and one still loading is not compared with its
    // file: wait, or an edit reads as saved.
    auto mesh = std::dynamic_pointer_cast<PhBoxMesh3dResource>(
        std::static_pointer_cast<PhResource>(PhAssetServer::referenceResolver()
                                                 .resolve(id, nullptr)
                                                 .objectRef()));
    if (mesh)
      mesh->waitLoaded(std::chrono::seconds(30));
    return mesh;
  };
  ASSERT_NE(resolved(), nullptr);
  resolved()->setSize({4.0f, 4.0f, 4.0f});
  ASSERT_TRUE(engine.hasUnsavedChanges());

  ASSERT_TRUE(engine.closeProject(PhUnsavedChanges::Discard));
  ASSERT_NE(engine.openProject(first.string()), nullptr);
  ASSERT_NE(resolved(), nullptr);
  EXPECT_EQ(resolved()->size().x(), 1.0f) << "Discard dropped it";
  resolved()->setSize({2.0f, 2.0f, 2.0f});
  EXPECT_TRUE(assets.isAssetModified(box)) << "an edit after reopening counts";

  const fs::path copy = _dir / "Copy";
  ASSERT_TRUE(PhProject::createFrom(copy.string(), "Copy", first.string()));
  ASSERT_NE(engine.openProject(copy.string()), nullptr);
  EXPECT_EQ(resolved()->size().x(), 1.0f)
      << "the copy's file, not the first project's edit";
}

} // namespace
