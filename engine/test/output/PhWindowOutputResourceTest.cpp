#include "resource/output/PhWindowOutputResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhDisplay.hpp"
#include "os/PhFilePath.hpp"
#include "resource/PhResourceServer.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// How a window device presents belongs to the show, the same way a mapping file
// in any other tool carries its own output setup: which screen, whether it
// takes that screen over, how large it is otherwise.
//
// The one rule that makes this survive travel is that **the screen is named,
// not numbered**. An SDL_DisplayID is only valid within the run that read it,
// so the name is what is stored and the number is derived whenever a window is
// opened -- and a name nothing answers to falls back to the primary display,
// which is what a project opened at another venue looks like. Beside the name
// goes the connector, since two screens of one model share a name.
namespace {

namespace fs = std::filesystem;

class PhWindowOutputResourceTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static fs::path _root;
  std::shared_ptr<PhWindowOutputResource> _device;

  static void SetUpTestSuite() {
    // A directory of this process's own. Tests run as parallel processes and
    // each sets the suite up for itself: under one name they shared, one
    // emptied the directory another was in the middle of using.
    _root =
        fs::temp_directory_path() / ("ph_window_output_resource_test_" +
                                     std::to_string(std::random_device{}()));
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

// Choosing a screen resolves to the id that screen has right now.
TEST_F(PhWindowOutputResourceTest, AChosenScreenResolvesToItsIdNow) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";
  const PhDisplayInfo &screen = displays.back();

  _device->setScreen(screen.label);
  _device->setFullscreen(true);

  EXPECT_EQ(_device->getScreen(), screen.label);
  EXPECT_EQ(_device->occupiedDisplay(), screen.id);
  EXPECT_TRUE(_device->getFullscreen());
}

// ⚠️ Every attached screen can be chosen and lands where it was chosen --
// including each of several of one model, which a name alone cannot tell
// apart. What is written down is the name and the connector.
TEST_F(PhWindowOutputResourceTest, EveryAttachedScreenCanBeChosen) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";
  for (size_t i = 0; i < displays.size(); ++i)
    for (size_t j = i + 1; j < displays.size(); ++j)
      EXPECT_NE(displays[i].label, displays[j].label)
          << "two screens one choice";

  for (const PhDisplayInfo &screen : displays) {
    _device->setScreen(screen.label);
    EXPECT_EQ(_device->getScreen(), screen.label);
    EXPECT_EQ(_device->getScreenName(), screen.name);
    EXPECT_EQ(_device->getScreenPort(), screen.port);
    EXPECT_EQ(_device->occupiedDisplay(), screen.id) << screen.label;
  }
}

// A connector says where something is plugged in, not what: a different screen
// on the cable the show's projector was on is not the projector.
TEST_F(PhWindowOutputResourceTest, AConnectorAloneIsNotTheScreen) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";
  _device->setScreenName("A Screen Nobody Has");
  _device->setScreenPort(displays.front().port);
  EXPECT_EQ(_device->occupiedDisplay(), 0u);
}

// A project from before connectors were kept names a screen and nothing more.
// It still lands on a screen of that name.
TEST_F(PhWindowOutputResourceTest, ANameAloneStillFindsTheScreen) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";
  const PhDisplayInfo &screen = displays.back();

  _device->setScreenName(screen.name);
  _device->setScreenPort("");

  const uint32_t id = _device->occupiedDisplay();
  const auto landed =
      std::find_if(displays.begin(), displays.end(),
                   [&](const PhDisplayInfo &d) { return d.id == id; });
  ASSERT_NE(landed, displays.end());
  EXPECT_EQ(landed->name, screen.name);
}

// The entry for a screen that is not attached, chosen again from the dropdown,
// is its bare name. Taking it as a new name would forget the connector.
TEST_F(PhWindowOutputResourceTest, ChoosingTheMissingScreenAgainKeepsItsPort) {
  _device->setScreenName("A Screen Nobody Has");
  _device->setScreenPort("somewhere");
  _device->setScreen(_device->getScreen());
  EXPECT_EQ(_device->getScreenName(), "A Screen Nobody Has");
  EXPECT_EQ(_device->getScreenPort(), "somewhere");
}

// Choosing the primary entry is how a screen assignment is undone: one control,
// not a separate clear that could disagree with it.
TEST_F(PhWindowOutputResourceTest, ChoosingPrimaryUndoesTheAssignment) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to name";

  _device->setScreen(displays.back().label);
  ASSERT_EQ(_device->getScreen(), displays.back().label);

  _device->setScreen("Primary display");
  EXPECT_EQ(_device->getScreen(), "Primary display");
  EXPECT_EQ(_device->getScreenName(), "");
  EXPECT_EQ(_device->getScreenPort(), "");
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
    EXPECT_NE(options.find(display.label), std::string::npos)
        << display.label << " is attached but not offered";
}

// A window runs at its own size, which starts at 1920x1080 like the rest.
TEST_F(PhWindowOutputResourceTest, AWindowRunsAtItsOwnSize) {
  EXPECT_EQ(_device->getWindowSize(), PhVector2i(1920, 1080));
  EXPECT_EQ(_device->defaultResolution(), PhVector2i(1920, 1080));
  _device->setWindowSize({640, 480});
  EXPECT_EQ(_device->getWindowSize(), PhVector2i(640, 480));
  EXPECT_EQ(_device->defaultResolution(), PhVector2i(640, 480));
}

// Editing a device rebuilds the target built from it -- the server compares
// versions, so the window has to move when the screen does.
TEST_F(PhWindowOutputResourceTest, ReassigningInvalidatesTheLiveTarget) {
  const uint64_t before = _device->getVersion();
  _device->setFullscreen(true);
  EXPECT_NE(_device->getVersion(), before)
      << "the window would stay on the screen it was opened on";
}

// Everything above is worth nothing if it does not survive closing the project.
TEST_F(PhWindowOutputResourceTest, WhatIsAuthoredSurvivesTheProjectClosing) {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  auto *resources = PhEngine::getInstance().findSubsystem<PhResourceServer>();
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
    device->setScreenName("DisplayPort-2");
    device->setScreenPort("desktop:3840,0");
    device->setFullscreen(true);
    device->setWindowSize({640, 480});
    device->setOutputColor(PhOutputColor::Pq);
    device->setHdrMasteringDisplay(PhHdrMasteringDisplay::P3D65);
    device->setHdrMaxMasteringLuminance(4000.0f);
    device->setHdrMinMasteringLuminance(0.005f);
    device->setHdrMaxContentLightLevel(1200.0f);
    device->setHdrMaxFrameAverageLightLevel(400.0f);
    ASSERT_TRUE(assets->saveInstanceAsset(path));
  }

  // Drop it the way closing a project does, then open the asset again.
  resources->destroy(id);
  auto reopened = std::dynamic_pointer_cast<PhWindowOutputResource>(
      assets->openAsset(path));
  ASSERT_NE(reopened, nullptr);

  EXPECT_EQ(reopened->getScreen(), "DisplayPort-2");
  EXPECT_EQ(reopened->getScreenPort(), "desktop:3840,0")
      << "without the connector, two of one model are one again";
  EXPECT_TRUE(reopened->getFullscreen());
  EXPECT_EQ(reopened->getWindowSize(), PhVector2i(640, 480));
  EXPECT_EQ(reopened->getOutputColor(), PhOutputColor::Pq);
  PhHdrMetadata graded;
  graded.masteringDisplay = PhHdrMasteringDisplay::P3D65;
  graded.maxMasteringLuminance = 4000.0f;
  graded.minMasteringLuminance = 0.005f;
  graded.maxContentLightLevel = 1200.0f;
  graded.maxFrameAverageLightLevel = 400.0f;
  EXPECT_EQ(reopened->getHdrMetadata(), graded);
}

// What an HDR signal declares is read when the device opens, so changing it
// rebuilds the target -- and leaves it alone when nothing changed.
TEST_F(PhWindowOutputResourceTest, HdrMetadataEditsRebuildTheTarget) {
  EXPECT_EQ(_device->getHdrMetadata(), PhHdrMetadata{});
  EXPECT_FALSE(_device->outputIsHdr());
  _device->setOutputColor(PhOutputColor::Hlg);
  EXPECT_TRUE(_device->outputIsHdr());

  uint64_t before = _device->getVersion();
  _device->setHdrMaxContentLightLevel(1000.0f);
  EXPECT_NE(_device->getVersion(), before);
  EXPECT_EQ(_device->getHdrMetadata().maxContentLightLevel, 1000.0f);

  before = _device->getVersion();
  _device->setHdrMaxContentLightLevel(1000.0f);
  EXPECT_EQ(_device->getVersion(), before);
}
