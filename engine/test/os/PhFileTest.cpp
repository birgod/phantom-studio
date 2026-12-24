#include <os/PhAtomicFile.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

fs::path tempRoot(const char *name) {
  auto root = fs::temp_directory_path() / name;
  fs::remove_all(root);
  fs::create_directories(root);
  return root;
}

} // namespace

TEST(PhFilePathTest, ResolvesVirtualRoots) {
  const auto root = tempRoot("phantom-file-path-test");

  PhFilePath::setProjectRoot(root / "project");
  PhFilePath::setAssetsRoot(root / "assets");
  PhFilePath::setUserRoot(root / "user");
  PhFilePath::setCacheRoot(root / "cache");
  PhFilePath::setExeRoot(root / "exe");

  EXPECT_EQ(PhFilePath::resolve("project://phantom.toml"),
            root / "project" / "phantom.toml");
  EXPECT_EQ(PhFilePath::resolve("project://nested\\phantom.toml"),
            root / "project" / "nested" / "phantom.toml");
  EXPECT_EQ(PhFilePath::resolve("assets://models/a.glb"),
            root / "assets" / "models" / "a.glb");
  EXPECT_EQ(PhFilePath::resolve("user://config.toml"),
            root / "user" / "config.toml");
  EXPECT_EQ(PhFilePath::resolve("cache://thumbnails/a.bin"),
            root / "cache" / "thumbnails" / "a.bin");
  EXPECT_EQ(PhFilePath::resolve("exe://shader/grid.vert.spv"),
            root / "exe" / "shader" / "grid.vert.spv");
  EXPECT_FALSE(PhFilePath::hasVirtualPrefix("unknown://old/path.txt"));
}

// The standard library's own conversions too, on Windows whatever the
// machine's code page: PhUtf8.manifest reached this executable.
TEST(PhFilePathTest, APathInAStringIsUtf8) {
  EXPECT_EQ(fs::path("動き"), PhFilePath::fromUtf8("動き"));
  EXPECT_EQ(fs::path(u8"動き").string(), "動き");
}

// Installed plugins and logs go to local://: a user root someone chose (a
// --user-dir, a test) must take them along, or on Windows they land in the
// real profile.
TEST(PhFilePathTest, TheLocalRootFollowsAChosenUserRoot) {
  const auto root = tempRoot("phantom-file-path-local-test");
  PhFilePath::setUserRoot(root / "user");
  EXPECT_EQ(PhFilePath::localRoot(), root / "user");
  EXPECT_EQ(PhFilePath::resolve("local://plugins/A"),
            root / "user" / "plugins" / "A");
  EXPECT_TRUE(PhFilePath::hasVirtualPrefix("local://logs"));

  PhFilePath::setLocalRoot(root / "local");
  EXPECT_EQ(PhFilePath::resolve("local://plugins/A"),
            root / "local" / "plugins" / "A");
  PhFilePath::setLocalRoot({});
  EXPECT_EQ(PhFilePath::localRoot(), root / "user");
}

// Two applications of one name, from two makers, keep their files apart.
TEST(PhFilePathTest, AnApplicationsFilesAreUnderItsOrganization) {
  PhFilePath::setUserRoot({});
  PhFilePath::setCacheRoot({});
  PhFilePath::setApplicationInfo("", "PhPathTestShow");
  const fs::path cache = PhFilePath::cacheRoot();
  EXPECT_NE(cache.string().find("PhPathTestShow"), std::string::npos);
  PhFilePath::setApplicationInfo("PhPathTestCompany", "PhPathTestShow");
  const fs::path within = fs::path("PhPathTestCompany") / "PhPathTestShow";
  EXPECT_NE(PhFilePath::cacheRoot().string().find(within.string()),
            std::string::npos)
      << PhFilePath::cacheRoot();
#ifdef _WIN32
  EXPECT_TRUE(PhFilePath::localRoot().string().ends_with(within.string()))
      << PhFilePath::localRoot();
#endif
  PhFilePath::setApplicationInfo("", "");
}

TEST(PhFileTest, WritesAndReadsVirtualPath) {
  const auto root = tempRoot("phantom-file-test");
  PhFilePath::setUserRoot(root / "user");

  PhFile file("user://settings/test.txt");
  ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate))
      << file.errorString();
  ASSERT_TRUE(file.write("hello"));
  file.close();

  EXPECT_TRUE(PhFile::exists("user://settings/test.txt"));
  EXPECT_EQ(PhFile::size("user://settings/test.txt"), 5u);

  ASSERT_TRUE(file.open("user://settings/test.txt", PhFile::ReadOnly))
      << file.errorString();
  EXPECT_EQ(file.readAll(), "hello");
  file.close();
}

TEST(PhFileTest, CopiesAndRenamesFiles) {
  const auto root = tempRoot("phantom-file-copy-test");
  PhFilePath::setCacheRoot(root / "cache");

  PhFile file("cache://source.bin");
  ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate));
  ASSERT_TRUE(file.write("abc"));
  file.close();

  EXPECT_TRUE(PhFile::copy("cache://source.bin", "cache://nested/copy.bin"));
  EXPECT_TRUE(PhFile::exists("cache://nested/copy.bin"));
  EXPECT_TRUE(PhFile::rename("cache://nested/copy.bin", "cache://renamed.bin"));
  EXPECT_FALSE(PhFile::exists("cache://nested/copy.bin"));
  EXPECT_TRUE(PhFile::remove("cache://renamed.bin"));
}

// A scanner or an indexer holds a new file for a moment, and Windows renames
// none that is held.
TEST(PhFileTest, ARenameOutlastsAMomentsHold) {
  const auto root = tempRoot("phantom-file-held-test");
  std::ofstream(root / "held.txt") << "held";
  std::ifstream holder(root / "held.txt");
  ASSERT_TRUE(holder.is_open());
  std::thread letsGo([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    holder.close();
  });
  EXPECT_TRUE(PhFile::rename((root / "held.txt").string(),
                             (root / "renamed.txt").string()));
  letsGo.join();
  EXPECT_TRUE(fs::exists(root / "renamed.txt"));
}

TEST(PhFileTest, HandlesUtf8Paths) {
  const auto root = tempRoot("phantom-file-utf8-test");
  PhFilePath::setUserRoot(root / "user");

  const std::string path =
      "user://texts/nihongo-\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E.txt";
  PhFile file(path);
  ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      << file.errorString();
  ASSERT_TRUE(file.write("hello utf8 path\n"));
  file.close();

  EXPECT_TRUE(PhFile::exists(path));
  ASSERT_TRUE(file.open(path, PhFile::ReadOnly | PhFile::Text))
      << file.errorString();
  EXPECT_EQ(file.readAll(), "hello utf8 path\n");
}

TEST(PhFileTest, NormalizesTextLineEndings) {
  const auto root = tempRoot("phantom-file-text-test");
  PhFilePath::setCacheRoot(root / "cache");

  PhFile file("cache://lines.txt");
  ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      << file.errorString();
  ASSERT_TRUE(file.write("a\r\nb\rc\n"));
  file.close();

  ASSERT_TRUE(file.open("cache://lines.txt", PhFile::ReadOnly | PhFile::Text))
      << file.errorString();
  EXPECT_EQ(file.readAll(), "a\nb\nc\n");
}

// A generated file rewritten with the same bytes still counts as changed to
// everything watching it: MSBuild rebuilds the whole assembly, a language
// server rescans, a file watcher fires. The engine regenerates the script API
// and the .csproj on every start, so this is the difference between a launch
// that compiles and one that does not.
TEST(PhFileTest, WritingTheSameTextLeavesTheFileAlone) {
  const auto root = tempRoot("phantom-file-unchanged-test");
  const auto file = root / "generated.txt";

  EXPECT_TRUE(PhFile::writeTextIfChanged(file.string(), "one"));
  ASSERT_TRUE(fs::exists(file));
  const auto written = fs::last_write_time(file);

  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  EXPECT_TRUE(PhFile::writeTextIfChanged(file.string(), "one"));
  EXPECT_EQ(fs::last_write_time(file), written) << "the file was touched";

  EXPECT_TRUE(PhFile::writeTextIfChanged(file.string(), "two"));
  EXPECT_NE(fs::last_write_time(file), written);
  PhFile read(file.string());
  ASSERT_TRUE(read.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_EQ(read.readAll(), "two");
}

// Tests trash into a directory of their own; a second deletion of the same
// name does not overwrite the first.
TEST(PhFileTest, MoveToTrashUsesTheTrashRoot) {
  const auto root = tempRoot("phantom-file-trash-root-test");
  const auto trash = PhFilePath::trashRoot();
  ASSERT_FALSE(trash.empty());

  for (const char *text : {"first", "second"}) {
    const auto file = root / "victim.txt";
    std::ofstream(file) << text;
    EXPECT_TRUE(PhFile::moveToTrash(file.string()));
    EXPECT_FALSE(fs::exists(file));
  }
  EXPECT_TRUE(fs::exists(trash / "victim.txt"));
  EXPECT_TRUE(fs::exists(trash / "victim.txt.1"));
}

#if defined(__linux__)
TEST(PhFileTest, MoveToTrashRemovesSourceAndRecords) {
  const auto root = tempRoot("phantom-file-trash-test");
  // The OS trash, redirected through XDG into a temp dir so the user's is
  // untouched.
  const auto trashRoot = PhFilePath::trashRoot();
  PhFilePath::setTrashRoot({});
  const auto xdg = root / "data";
  fs::create_directories(xdg);
  PhEnvironment::set("XDG_DATA_HOME", xdg.string());

  const auto file = root / "victim.txt";
  {
    std::ofstream(file) << "bye";
  }
  ASSERT_TRUE(fs::exists(file));

  EXPECT_TRUE(PhFile::moveToTrash(file.string()));
  EXPECT_FALSE(fs::exists(file)); // moved out of the source location
  EXPECT_TRUE(fs::exists(xdg / "Trash" / "files" / "victim.txt"));
  EXPECT_TRUE(fs::exists(xdg / "Trash" / "info" / "victim.txt.trashinfo"));

  PhEnvironment::unset("XDG_DATA_HOME");
  PhFilePath::setTrashRoot(trashRoot);
}
#endif

TEST(PhAtomicFileTest, ReplacesTheFileWholeAndLeavesNothingBehind) {
  const auto root = tempRoot("phantom-atomic-file-test");
  const auto target = root / "nested" / "session.toml";

  // The folder is made, as a plain write makes it.
  ASSERT_TRUE(phWriteFileAtomically(target.string(), "first\n"));
  ASSERT_TRUE(phWriteFileAtomically(target.string(), "second\nline\n"));

  std::ifstream in(target, std::ios::binary);
  const std::string read((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  EXPECT_EQ(read, "second\nline\n");

  // No temporary file is left beside it.
  size_t entries = 0;
  for ([[maybe_unused]] const auto &entry :
       fs::directory_iterator(target.parent_path()))
    ++entries;
  EXPECT_EQ(entries, 1u);
}

TEST(PhAtomicFileTest, TextHasThePlatformsLineEnds) {
  const auto root = tempRoot("phantom-atomic-file-text-test");
  const auto target = root / "a.toml";
  ASSERT_TRUE(phWriteFileAtomically(target.string(), "a\nb\n", true));

  std::ifstream in(target, std::ios::binary);
  const std::string read((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
#ifdef _WIN32
  EXPECT_EQ(read, "a\r\nb\r\n");
#else
  EXPECT_EQ(read, "a\nb\n");
#endif
  // And reads back as text the way PhFile wrote it before.
  PhFile file(target.string());
  ASSERT_TRUE(file.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_EQ(file.readAll(), "a\nb\n");
}

TEST(PhAtomicFileTest, AFailedWriteLeavesTheOldFile) {
  const auto root = tempRoot("phantom-atomic-file-fail-test");
  // A folder where the file would go: the rename over it is refused.
  const auto target = root / "taken";
  fs::create_directories(target / "inside");

  EXPECT_FALSE(phWriteFileAtomically(target.string(), "data"));
  EXPECT_TRUE(fs::is_directory(target / "inside"));
  size_t entries = 0;
  for ([[maybe_unused]] const auto &entry : fs::directory_iterator(root))
    ++entries;
  EXPECT_EQ(entries, 1u); // the temporary file is cleaned up
}

TEST(PhAtomicFileTest, ResolvesVirtualPaths) {
  const auto root = tempRoot("phantom-atomic-file-virtual-test");
  const auto previous = PhFilePath::projectRoot();
  PhFilePath::setProjectRoot(root);
  ASSERT_TRUE(
      phWriteFileAtomically("project://.phantom/session.toml", "x = 1\n"));
  EXPECT_TRUE(fs::exists(root / ".phantom" / "session.toml"));
  PhFilePath::setProjectRoot(previous);
}
