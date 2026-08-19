#include "PhWindowOutputResource.hpp"
#include "PhAssetServer.hpp"
#include "PhDisplay.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhResourceServer.hpp"

#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

// How a window device presents belongs to the show, the same way a mapping file
// in any other tool carries its own output setup: which screen, whether it
// takes that screen over, how large it is otherwise.
//
// The one rule that makes this survive travel is that **the screen is named,
// not numbered**. An SDL_DisplayID is only valid within the run that read it,
// so the name is what is stored and the number is derived whenever a window is
// opened -- and a name nothing answers to falls back to the primary display,
// which is what a project opened at another venue looks like.
namespace {

namespace fs = std::filesystem;

class PhWindowOutputResourceTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static fs::path _root;
  std::shared_ptr<PhWindowOutputResource> _device;

  static void SetUpTestSuite() {
    _root = fs::temp_directory_path() / "ph_window_output_resource_test";
    fs::remove_all(_root);
    fs::create_directories(_root / "assets");
    PhFilePath::setProjectRoot(_root);
    PhFilePath::setAssetsRoot(PhFilePath::toUtf8(_root / "assets"));
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
    fs::remove_all(_root);
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    _device = std::make_shared<PhWindowOutputResource>();
    _device->setName("Projector L");
  }

  void TearDown() override { _device.reset(); }
};

bool PhWindowOutputResourceTest::_engineReady = false;
fs::path PhWindowOutputResourceTest::_root;

} // namespace

// A fresh device answers for itself: the primary display, windowed. Not an
// empty value -- there is nothing missing here.
TEST_F(PhWindowOutputResourceTest, AFreshDeviceReadsAsPrimaryAndWindowed) {
  EXPECT_EQ(_device->getScreen(), "Primary display");
  EXPECT_FALSE(_device->getFullscreen());
  EXPECT_EQ(_device->occupiedDisplay(), 0u);
}

// Naming a screen resolves to the id that screen has right now.
TEST_F(PhWindowOutputResourceTest, ANamedScreenResolvesToItsIdNow) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";
  const PhDisplayInfo &screen = displays.back();

  _device->setScreen(screen.name);
  _device->setFullscreen(true);

  EXPECT_EQ(_device->getScreen(), screen.name);
  EXPECT_EQ(_device->occupiedDisplay(), screen.id);
  EXPECT_TRUE(_device->getFullscreen());
}

// Choosing the primary entry is how a screen assignment is undone: one control,
// not a separate clear that could disagree with it.
TEST_F(PhWindowOutputResourceTest, ChoosingPrimaryUndoesTheAssignment) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";

  _device->setScreen(displays.back().name);
  ASSERT_EQ(_device->getScreen(), displays.back().name);

  _device->setScreen("Primary display");
  EXPECT_EQ(_device->getScreen(), "Primary display");
  EXPECT_EQ(_device->occupiedDisplay(), 0u);
}

// ⚠️ The rule that makes a project travel: a screen nothing answers to is the
// primary display, not a stale number pointing at whatever inherited it. This
// is a project opened at another venue, and re-patching starts here.
TEST_F(PhWindowOutputResourceTest, AScreenThatIsGoneFallsBackToPrimary) {
  _device->setScreen("A Screen Nobody Has");
  EXPECT_EQ(_device->getScreen(), "A Screen Nobody Has")
      << "the show still says where this is meant to go";
  EXPECT_EQ(_device->occupiedDisplay(), 0u);
}

// A projector that is unplugged must still read as "meant to go there" in the
// dropdown. Dropping it from the list would hide the fault behind an answer
// that looks deliberate.
TEST_F(PhWindowOutputResourceTest, AScreenThatIsNotAttachedIsStillListed) {
  _device->setScreen("A Screen Nobody Has");
  EXPECT_NE(_device->getScreenOptions().find("A Screen Nobody Has"),
            std::string::npos);
}

// The dropdown offers what is attached, plus the standing default first.
TEST_F(PhWindowOutputResourceTest, TheScreenListOffersWhatIsAttached) {
  const std::string options = _device->getScreenOptions();
  EXPECT_EQ(options.rfind("Primary display", 0), 0u)
      << "the default is the first entry, not an empty line";
  for (const PhDisplayInfo &display : PhDisplay::list())
    EXPECT_NE(options.find(display.name), std::string::npos)
        << display.name << " is attached but not offered";
}

// The window's own size is not the surface's: a 4K output can be watched in a
// small window while rigging.
TEST_F(PhWindowOutputResourceTest, TheWindowSizeIsItsOwnValue) {
  EXPECT_EQ(_device->getWindowSize(), PhVector2i(1280, 720));
  _device->setWindowSize({640, 480});
  EXPECT_EQ(_device->getWindowSize(), PhVector2i(640, 480));
  EXPECT_EQ(_device->defaultResolution(), PhVector2i(1280, 720))
      << "the surface a new output node gets is a separate answer";
}

// Editing a device rebuilds the target built from it -- the server compares
// versions, so the window has to move when the screen does.
TEST_F(PhWindowOutputResourceTest, ReassigningInvalidatesTheLiveTarget) {
  const uint64_t before = _device->getVersion();
  _device->setFullscreen(true);
  EXPECT_NE(_device->getVersion(), before)
      << "the window would stay on the screen it was opened on";
}

// ⚠️ Everything above is worth nothing if it does not survive closing the
// project, and it did not: an instance-backed .res is *saved* generically but
// **loaded only for a type that asks**, by calling loadInstanceData from
// loadSource. A device that does not ask saves perfectly well and comes back
// with its defaults -- nothing fails, nothing is logged, and the file on disk
// is correct, so the only way to see it is to reopen the project.
TEST_F(PhWindowOutputResourceTest, WhatIsAuthoredSurvivesTheProjectClosing) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *resources = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  ASSERT_NE(assets, nullptr);
  ASSERT_NE(resources, nullptr);

  const std::string path =
      PhFilePath::toUtf8(_root / "assets" / "Projector L.asset");
  ASSERT_TRUE(assets->createAsset("WindowOutputResource", path));
  const PhAsset *asset = assets->getByPath(path);
  ASSERT_NE(asset, nullptr);
  const std::string id = asset->id;

  {
    auto device = std::dynamic_pointer_cast<PhWindowOutputResource>(
        assets->openAsset(path));
    ASSERT_NE(device, nullptr);
    device->setScreen("DisplayPort-2");
    device->setFullscreen(true);
    device->setWindowSize({640, 480});
    ASSERT_TRUE(assets->saveInstanceAsset(path));
  }

  // Drop it the way closing a project does, then open the asset again.
  resources->destroy(id);
  auto reopened = std::dynamic_pointer_cast<PhWindowOutputResource>(
      assets->openAsset(path));
  ASSERT_NE(reopened, nullptr);

  EXPECT_EQ(reopened->getScreen(), "DisplayPort-2");
  EXPECT_TRUE(reopened->getFullscreen());
  EXPECT_EQ(reopened->getWindowSize(), PhVector2i(640, 480));
}
