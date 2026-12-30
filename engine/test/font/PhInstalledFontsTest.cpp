#include "PhEngine.hpp"
#include "font/PhFontFace.hpp"
#include "font/PhFontSystem.hpp"
#include "os/PhFilePath.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/font/PhSystemFontResource.hpp"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Fonts that are installed and removed while this runs. It has two folders of
// its own for the computer's: one that is there from the start and one that is
// not, as the user's own on Windows. fontconfig is told before it starts.
namespace {
namespace fs = std::filesystem;

const fs::path &place() {
  static const fs::path dir = [] {
    std::random_device random;
    return fs::temp_directory_path() /
           ("ph-installed-" + std::to_string(random()));
  }();
  return dir;
}
fs::path everyones() { return place() / "everyones"; }
fs::path ones() { return place() / "mine" / "fonts"; }

// Some of this computer's that come with the systems.
std::vector<fs::path> samples() {
  static const std::vector<fs::path> found = [] {
    std::vector<fs::path> files;
    for (const char *file :
         {"C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/times.ttf",
          "C:/Windows/Fonts/cour.ttf",
          "/System/Library/Fonts/Supplemental/Arial.ttf",
          "/System/Library/Fonts/Supplemental/Times New Roman.ttf",
          "/System/Library/Fonts/Supplemental/Courier New.ttf",
          "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
          "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
          "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"})
      if (fs::exists(file))
        files.push_back(file);
    return files;
  }();
  return found;
}

std::string familyOf(const fs::path &file) {
  for (const PhFontFaceInfo &font : PhFontSystem::listFonts())
    if (fs::path(font.file).filename() == file.filename())
      return font.family;
  return {};
}

class PhInstalledFontsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (samples().size() < 3)
      GTEST_SKIP() << "none of the fonts this goes by on this computer";
    install(samples()[0], everyones());
    ASSERT_TRUE(PhEngine::instance().initialize());
    ASSERT_EQ(PhFontSystem::listFamilies().size(), 1u);
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    if (samples().size() < 3)
      GTEST_SKIP() << "none of the fonts this goes by on this computer";
  }
  void TearDown() override {
    std::error_code ec;
    for (const fs::path &file : samples())
      if (file != samples()[0])
        fs::remove(everyones() / file.filename(), ec);
    fs::remove_all(ones(), ec);
    PhFontSystem::refresh();
  }

  static void install(const fs::path &file, const fs::path &folder) {
    fs::create_directories(folder);
    fs::copy_file(file, folder / file.filename(),
                  fs::copy_options::overwrite_existing);
  }
};

} // namespace

TEST_F(PhInstalledFontsTest, OneThatIsInstalledIsThereAfterALook) {
  EXPECT_FALSE(PhFontSystem::refresh()) << "nothing changed";
  install(samples()[1], everyones());
  EXPECT_EQ(PhFontSystem::listFamilies().size(), 1u) << "not looked yet";
  EXPECT_TRUE(PhFontSystem::refresh());
  EXPECT_FALSE(familyOf(samples()[1]).empty());
  EXPECT_FALSE(PhFontSystem::refresh());

  // Another right behind it, within the same second.
  install(samples()[2], everyones());
  EXPECT_TRUE(PhFontSystem::refresh());
  EXPECT_FALSE(familyOf(samples()[2]).empty());
  EXPECT_EQ(PhFontSystem::listFamilies().size(), 3u);

  fs::remove(everyones() / samples()[1].filename());
  EXPECT_TRUE(PhFontSystem::refresh());
  EXPECT_TRUE(familyOf(samples()[1]).empty());
  EXPECT_EQ(PhFontSystem::listFamilies().size(), 2u);
}

TEST_F(PhInstalledFontsTest, AFolderThatWasNotThereIsLookedIn) {
  ASSERT_FALSE(fs::exists(ones()));
  install(samples()[1], ones());
  EXPECT_TRUE(PhFontSystem::refresh());
  const std::string family = familyOf(samples()[1]);
  ASSERT_FALSE(family.empty());
  EXPECT_EQ(PhFontSystem::find("", family)->family, family);

  // And one in it.
  install(samples()[2], ones() / "more");
  EXPECT_TRUE(PhFontSystem::refresh());
  EXPECT_FALSE(familyOf(samples()[2]).empty());
  fs::remove(ones() / "more" / samples()[2].filename());
  EXPECT_TRUE(PhFontSystem::refresh());
  EXPECT_TRUE(familyOf(samples()[2]).empty());
}

TEST_F(PhInstalledFontsTest, AFontOfTheProjectIsItselfOnceItIsInstalled) {
  install(samples()[1], everyones());
  ASSERT_TRUE(PhFontSystem::refresh());
  const std::string there = familyOf(samples()[0]);
  const std::string missing = familyOf(samples()[1]);
  fs::remove(everyones() / samples()[1].filename());
  ASSERT_TRUE(PhFontSystem::refresh());

  auto &resources = PhEngine::instance().getSubsystem<PhResourceServer>();
  const auto make = [&](const char *id, const std::string &family) {
    auto font = resources.create<PhSystemFontResource>(id);
    font->setFamily(family);
    return font;
  };
  const auto kept = make("kept", there);
  const auto late = make("late", missing);
  ASSERT_TRUE(late->isFaceReady()) << "another stands in for it";
  ASSERT_EQ(late->face()->file(), kept->face()->file());

  const auto standIn = late->face();
  const uint64_t keptVersion = kept->version(), lateVersion = late->version();
  install(samples()[1], everyones());
  ASSERT_TRUE(PhFontSystem::refresh());
  int heardOfKept = 0, heardOfLate = 0;
  kept->changed().connect(
      [&](const PhResourceChangedEvent &) { ++heardOfKept; });
  late->changed().connect(
      [&](const PhResourceChangedEvent &) { ++heardOfLate; });
  phFollowInstalledFonts(resources);
  resources.processQueuedReloads();
  EXPECT_EQ(heardOfLate, 1) << "what a scene that is stopped goes by";
  EXPECT_EQ(heardOfKept, 0);
  EXPECT_EQ(fs::path(late->face()->file()).filename(), samples()[1].filename());
  EXPECT_NE(late->version(), lateVersion);
  EXPECT_EQ(kept->version(), keptVersion) << "it is as it was";
  EXPECT_TRUE(standIn->isReady()) << "for a layout that holds it";
  resources.destroy("kept");
  resources.destroy("late");
}

TEST_F(PhInstalledFontsTest, FontsAreFoundWhileOthersAreRead) {
  const std::string family = familyOf(samples()[0]);
  std::atomic<bool> isOver = false;
  std::atomic<int> missed = 0;
  std::vector<std::thread> threads;
  for (int i = 0; i < 3; ++i)
    threads.emplace_back([&] {
      while (!isOver) {
        const auto found = PhFontSystem::faceFor(family);
        if (!found || found->family != family || !PhFontSystem::findFor(U'A') ||
            PhFontSystem::listFonts().empty())
          ++missed;
      }
    });
  for (int i = 0; i < 5; ++i) {
    install(samples()[1], everyones());
    EXPECT_TRUE(PhFontSystem::refresh());
    fs::remove(everyones() / samples()[1].filename());
    EXPECT_TRUE(PhFontSystem::refresh());
  }
  isOver = true;
  for (std::thread &thread : threads)
    thread.join();
  EXPECT_EQ(missed, 0);
}

int main(int argc, char **argv) {
  fs::create_directories(everyones());
  const fs::path config = place() / "fonts.conf";
  std::ofstream(config) << "<?xml version=\"1.0\"?><fontconfig><dir>"
                        << PhFilePath::toUtf8(everyones()) << "</dir><dir>"
                        << PhFilePath::toUtf8(ones()) << "</dir><cachedir>"
                        << PhFilePath::toUtf8(place() / "cache")
                        << "</cachedir></fontconfig>";
#ifdef _WIN32
  _putenv_s("FONTCONFIG_FILE", PhFilePath::toUtf8(config).c_str());
#else
  setenv("FONTCONFIG_FILE", config.c_str(), 1);
#endif
  ::testing::InitGoogleTest(&argc, argv);
  const int result = RUN_ALL_TESTS();
  std::error_code ec;
  fs::remove_all(place(), ec);
  return result;
}
