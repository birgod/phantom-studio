#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <filesystem>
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
