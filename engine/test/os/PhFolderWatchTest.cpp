#include <os/PhFilePath.hpp>
#include <os/PhFolderWatch.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

class PhFolderWatchTest : public ::testing::Test {
protected:
  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("PhFolderWatch_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "in");
    settings.path = PhFilePath::toUtf8(root / "in");
  }
  void TearDown() override {
    std::error_code ignored;
    fs::permissions(root / "in", fs::perms::owner_all, ignored);
    fs::remove_all(root, ignored);
  }
  void write(const std::string &name, const std::string &text = "x") {
    const fs::path file = root / "in" / PhFilePath::fromUtf8(name);
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
  }
  // As one that has lain there for an hour.
  void writeOld(const std::string &name) {
    write(name);
    fs::last_write_time(root / "in" / name,
                        fs::file_time_type::clock::now() - 1h);
  }
  // What it has told, as "+a.png", "~a.png" and "-a.png".
  std::vector<std::string> told(PhFolderWatch &watch) {
    for (const PhFileEvent &event : watch.poll()) {
      const char *sign = event.change == PhFileChange::Created    ? "+"
                         : event.change == PhFileChange::Modified ? "~"
                                                                  : "-";
      events.push_back(sign +
                       event.path.substr(event.path.find_last_of("/\\") + 1));
    }
    return events;
  }
  static std::vector<std::string> names(const PhFolderWatch &watch) {
    std::vector<std::string> names;
    for (const auto &file : watch.listing()->files)
      names.push_back(file.path.substr(file.path.find_last_of("/\\") + 1));
    return names;
  }
  static bool eventually(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 15s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      std::this_thread::sleep_for(10ms);
    }
    return true;
  }
  static bool isRead(const PhFolderWatch &watch) {
    return eventually([&] { return watch.listing()->wasRead; });
  }

  using Names = std::vector<std::string>;
  fs::path root;
  PhFolderWatch::Settings settings;
  Names events;
};

} // namespace

TEST(PhFolderWatchNames, AreFoundByAStarAndAQuestionMark) {
  const auto matches = PhFolderWatch::matches;
  EXPECT_TRUE(matches("guest_01.PNG", "guest_*.png"));
  EXPECT_TRUE(matches("a.b.c", "*.c"));
  EXPECT_TRUE(matches("aXbXc", "a*b*c"));
  EXPECT_TRUE(matches("写真.jpg", "??.jpg"));
  EXPECT_TRUE(matches("", "*"));
  EXPECT_FALSE(matches("guest.png", "guest_*"));
  EXPECT_FALSE(matches("a.png2", "*.png"));
  EXPECT_FALSE(matches("ab", "?"));
  EXPECT_FALSE(matches("a", ""));
}

TEST(PhFolderWatchNames, AreInTheOrderOfTheirNumbers) {
  std::vector<std::string> names = {"photo10", "Photo2", "photo1",  "photo",
                                    "a9b",     "a10",    "photo02", "photo2"};
  std::ranges::sort(names, PhFolderWatch::comesBefore);
  EXPECT_EQ(names,
            (std::vector<std::string>{"a9b", "a10", "photo", "photo1", "Photo2",
                                      "photo02", "photo2", "photo10"}));
}

TEST_F(PhFolderWatchTest, TellsWhatComesChangesAndGoes) {
  writeOld("old.png");
  PhFolderWatch watch(settings);
  ASSERT_TRUE(isRead(watch));
  EXPECT_EQ(names(watch), Names{"old.png"});
  EXPECT_TRUE(told(watch).empty()) << "what is there is no news";

  write("new.png");
  ASSERT_TRUE(eventually([&] { return told(watch) == Names{"+new.png"}; }));
  EXPECT_EQ(names(watch), (Names{"new.png", "old.png"}));
  write("old.png", "larger");
  ASSERT_TRUE(eventually([&] { return told(watch).size() == 2; }));
  EXPECT_EQ(events.back(), "~old.png");
  fs::remove(root / "in" / "new.png");
  ASSERT_TRUE(eventually([&] { return told(watch).size() == 3; }));
  EXPECT_EQ(events.back(), "-new.png");
  EXPECT_EQ(names(watch), Names{"old.png"});
}

// A picture that is being copied is none yet, however long that takes.
TEST_F(PhFolderWatchTest, WaitsUntilAFileIsWhole) {
  PhFolderWatch watch(settings);
  ASSERT_TRUE(isRead(watch));
  {
    std::ofstream file(root / "in" / "large.png", std::ios::binary);
    for (int i = 0; i < 25; ++i) {
      file << std::string(1000, 'x') << std::flush;
      std::this_thread::sleep_for(80ms);
      ASSERT_TRUE(told(watch).empty()) << "after " << i;
      ASSERT_TRUE(names(watch).empty());
    }
  }
  ASSERT_TRUE(eventually([&] { return !told(watch).empty(); }));
  EXPECT_EQ(events, Names{"+large.png"});
  EXPECT_EQ(watch.listing()->files.front().size, 25000u);
}

TEST_F(PhFolderWatchTest, PassesOverWhatIsNotAskedFor) {
  for (const char *name :
       {"a.png", "b.JPG", "c.txt", ".hidden.png", "d.png.part", "guest_1.png",
        "in/deep.png", ".git/x.png"})
    writeOld(name);
  settings.extensions = {"png", "jpg"};
  {
    PhFolderWatch watch(settings);
    ASSERT_TRUE(isRead(watch));
    EXPECT_EQ(names(watch), (Names{"a.png", "b.JPG", "guest_1.png"}));
  }
  settings.subfolders = true;
  settings.patterns = {"guest*", "DEEP.*"};
  {
    PhFolderWatch watch(settings);
    ASSERT_TRUE(isRead(watch));
    EXPECT_EQ(names(watch), (Names{"guest_1.png", "deep.png"}));
  }
  settings.patterns.clear();
  settings.extensions.clear();
  settings.tellExisting = true;
  {
    PhFolderWatch watch(settings);
    ASSERT_TRUE(isRead(watch));
    EXPECT_EQ(told(watch).size(), 5u);
  }
}

// A share that goes for a moment does not lose its files, nor bring them again.
TEST_F(PhFolderWatchTest, AFolderThatIsGoneIsNotAnEmptyOne) {
  writeOld("a.png");
  PhFolderWatch watch(settings);
  ASSERT_TRUE(isRead(watch));
  fs::rename(root / "in", root / "away");
  ASSERT_TRUE(eventually([&] { return !watch.listing()->error.empty(); }));
  EXPECT_EQ(names(watch), Names{"a.png"});
  std::ofstream(root / "away" / "b.png") << "x";
  fs::rename(root / "away", root / "in");
  ASSERT_TRUE(eventually([&] { return !told(watch).empty(); }));
  EXPECT_EQ(events, Names{"+b.png"});
  EXPECT_EQ(watch.listing()->error, "");
}

TEST_F(PhFolderWatchTest, SaysWhenItMayNotLook) {
#ifdef _WIN32
  GTEST_SKIP() << "permissions are others there";
#else
  writeOld("a.png");
  PhFolderWatch watch(settings);
  ASSERT_TRUE(isRead(watch));
  fs::permissions(root / "in", fs::perms::none);
  std::error_code error;
  fs::directory_iterator(root / "in", error);
  if (!error)
    GTEST_SKIP() << "run by one who may look anywhere";
  ASSERT_TRUE(eventually([&] { return !watch.listing()->error.empty(); }));
  EXPECT_EQ(names(watch), Names{"a.png"});
  EXPECT_TRUE(told(watch).empty());
#endif
}
