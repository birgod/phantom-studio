#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

#if defined(__linux__)
TEST(PhFileTest, MoveToTrashRemovesSourceAndRecords) {
  const auto root = tempRoot("phantom-file-trash-test");
  // Redirect the XDG trash into a temp dir so the user's trash is untouched.
  const auto xdg = root / "data";
  fs::create_directories(xdg);
  setenv("XDG_DATA_HOME", xdg.string().c_str(), 1);

  const auto file = root / "victim.txt";
  { std::ofstream(file) << "bye"; }
  ASSERT_TRUE(fs::exists(file));

  EXPECT_TRUE(PhFile::moveToTrash(file.string()));
  EXPECT_FALSE(fs::exists(file)); // moved out of the source location
  EXPECT_TRUE(fs::exists(xdg / "Trash" / "files" / "victim.txt"));
  EXPECT_TRUE(fs::exists(xdg / "Trash" / "info" / "victim.txt.trashinfo"));

  unsetenv("XDG_DATA_HOME");
}
#endif
