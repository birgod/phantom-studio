#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "common/PhEditorSessionBackend.hpp"
#include <os/PhFilePath.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

namespace fs = std::filesystem;

namespace {

// A project in a temporary folder, its roots pointed there for the test.
class PhEditorSessionTest : public ::testing::Test {
protected:
  void SetUp() override {
    _previousProject = PhFilePath::projectRoot();
    _previousAssets = PhFilePath::assetsRoot();
    // One folder per test: ctest runs them side by side, and a shared one
    // was removed from under whichever started first.
    _root = fs::weakly_canonical(
        fs::temp_directory_path() /
        ("phantom-editor-session-" +
         std::string(
             ::testing::UnitTest::GetInstance()->current_test_info()->name())));
    fs::remove_all(_root);
    fs::create_directories(_root / "assets");
    PhFilePath::setProjectRoot(_root);
    PhFilePath::setAssetsRoot(_root / "assets");
  }
  void TearDown() override {
    PhFilePath::setProjectRoot(_previousProject);
    PhFilePath::setAssetsRoot(_previousAssets);
    fs::remove_all(_root);
  }

  // As the editor writes a scene's path: absolute, '/' between the parts.
  std::string editorPath(const fs::path &path) const {
    return path.generic_string();
  }
  std::string sessionPath() const {
    return (_root / ".phantom" / "session.toml").string();
  }
  std::string readSession() const {
    std::ifstream in(sessionPath(), std::ios::binary);
    return {std::istreambuf_iterator<char>(in),
            std::istreambuf_iterator<char>()};
  }
  void writeSession(const std::string &bytes) const {
    fs::create_directories(_root / ".phantom");
    std::ofstream(sessionPath(), std::ios::binary) << bytes;
  }

  fs::path _root;

private:
  fs::path _previousProject;
  fs::path _previousAssets;
};

} // namespace

TEST_F(PhEditorSessionTest, ScenesAreKeptByWhereTheyAreInTheProject) {
  const std::string show = editorPath(_root / "assets" / "Show" / "Room.asset");
  PhEditorSession session;
  session.scenes.open = {show};
  session.scenes.active = show;
  PhSceneViewState view;
  view.scene = show;
  view.kind = "composite";
  view.fitted = true;
  session.scenes.views = {view};
  ASSERT_TRUE(PhEditorSessionBackend::save(session, sessionPath()));

  const std::string text = readSession();
  EXPECT_NE(text.find("assets://Show/Room.asset"), std::string::npos);
  EXPECT_EQ(text.find(_root.string()), std::string::npos);

  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(loaded, sessionPath()));
  ASSERT_EQ(loaded.scenes.open.size(), 1u);
  EXPECT_EQ(loaded.scenes.open[0], show);
  EXPECT_EQ(loaded.scenes.active, show);
  ASSERT_EQ(loaded.scenes.views.size(), 1u);
  EXPECT_EQ(loaded.scenes.views[0].scene, show);
  EXPECT_TRUE(loaded.scenes.views[0].fitted);
}

TEST_F(PhEditorSessionTest, AProjectMovedElsewhereStillOpensItsScenes) {
  PhEditorSession session;
  session.scenes.open = {editorPath(_root / "assets" / "Room.asset")};
  ASSERT_TRUE(PhEditorSessionBackend::save(session, sessionPath()));

  // The same project, found somewhere else.
  const fs::path moved = _root / "moved";
  fs::create_directories(moved / "assets");
  fs::create_directories(moved / ".phantom");
  fs::copy_file(sessionPath(), moved / ".phantom" / "session.toml");
  PhFilePath::setProjectRoot(moved);
  PhFilePath::setAssetsRoot(moved / "assets");

  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(
      loaded, (moved / ".phantom" / "session.toml").string()));
  ASSERT_EQ(loaded.scenes.open.size(), 1u);
  EXPECT_EQ(loaded.scenes.open[0], editorPath(moved / "assets" / "Room.asset"));
}

TEST_F(PhEditorSessionTest, AnAbsolutePathFromBeforeStillReads) {
  const std::string old = editorPath(_root / "assets" / "Old.asset");
  writeSession("[scenes]\nopen = ['" + old + "']\nactive = '" + old + "'\n");
  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(loaded, sessionPath()));
  ASSERT_EQ(loaded.scenes.open.size(), 1u);
  EXPECT_EQ(loaded.scenes.open[0], old);
  EXPECT_EQ(loaded.scenes.active, old);
}

TEST_F(PhEditorSessionTest, EachWorkbenchIsKeptAsItWasLeft) {
  PhEditorSession session;
  session.layout.workbench = "dock:mine";
  session.layout.arrangements = {{"edit", R"({"a":"b"})"},
                                 {"dock:mine", R"({"c":1})"}};
  ASSERT_TRUE(PhEditorSessionBackend::save(session, sessionPath()));

  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(loaded, sessionPath()));
  EXPECT_EQ(loaded.layout.workbench, "dock:mine");
  ASSERT_EQ(loaded.layout.arrangements.size(), 2u);
  EXPECT_EQ(loaded.layout.arrangements[0].workbench, "edit");
  EXPECT_EQ(loaded.layout.arrangements[0].state, R"({"a":"b"})");
  EXPECT_EQ(loaded.layout.arrangements[1].workbench, "dock:mine");
  EXPECT_EQ(loaded.layout.arrangements[1].state, R"({"c":1})");
}

TEST_F(PhEditorSessionTest, TheLayoutFromBeforeIsHowEditWasLeft) {
  writeSession("[layout]\ncurrent = '{\"a\":1}'\n"
               "[[layout.templates]]\nname = 'Wide'\nstate = '{\"b\":2}'\n");
  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(loaded, sessionPath()));
  ASSERT_EQ(loaded.layout.arrangements.size(), 1u);
  EXPECT_EQ(loaded.layout.arrangements[0].workbench, "edit");
  EXPECT_EQ(loaded.layout.arrangements[0].state, R"({"a":1})");
  ASSERT_EQ(loaded.layout.templates.size(), 1u);
  EXPECT_EQ(loaded.layout.templates[0].name, "Wide");
}

TEST_F(PhEditorSessionTest, NoSessionIsNotAnError) {
  PhEditorSession loaded;
  EXPECT_FALSE(PhEditorSessionBackend::load(loaded, sessionPath()));
  EXPECT_FALSE(fs::exists(sessionPath() + ".unreadable"));
}

// What a power cut leaves of a file written moments before: no bytes, zero
// bytes, or something cut off. Put aside, not overwritten by the empty session
// the editor goes on with.
TEST_F(PhEditorSessionTest, AnUnreadableSessionIsPutAside) {
  for (const std::string &bytes : {std::string(), std::string(512, '\0'),
                                   std::string("[scenes]\nopen = ['a")}) {
    writeSession(bytes);
    PhEditorSession loaded;
    EXPECT_FALSE(PhEditorSessionBackend::load(loaded, sessionPath()));
    EXPECT_TRUE(loaded.scenes.open.empty());
    EXPECT_FALSE(fs::exists(sessionPath()));
    ASSERT_TRUE(fs::exists(sessionPath() + ".unreadable"));
    EXPECT_EQ(fs::file_size(sessionPath() + ".unreadable"), bytes.size());
  }
}

TEST_F(PhEditorSessionTest, AViewKeepsItsQuality) {
  PhEditorSession saved;
  for (const char *quality : {"", "fast", "high"}) {
    PhSceneViewState view;
    view.scene = editorPath(_root / "assets" / ("A" + std::string(quality)));
    view.kind = "3d";
    view.quality = quality;
    saved.scenes.views.push_back(view);
  }
  ASSERT_TRUE(PhEditorSessionBackend::save(saved, sessionPath()));
  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(loaded, sessionPath()));
  ASSERT_EQ(loaded.scenes.views.size(), 3u);
  for (size_t i = 0; i < 3; ++i)
    EXPECT_EQ(loaded.scenes.views[i].quality, saved.scenes.views[i].quality);
}
