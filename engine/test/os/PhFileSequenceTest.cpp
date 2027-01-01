#include <os/PhFileSequence.hpp>

#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

class PhFileSequenceTest : public ::testing::Test {
protected:
  fs::path folder;

  void SetUp() override {
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    folder = fs::temp_directory_path() /
             (std::string("PhFileSequenceTest_") + test->name());
    fs::remove_all(folder);
    fs::create_directories(folder);
  }
  void TearDown() override { fs::remove_all(folder); }

  void make(const std::vector<std::string> &names) const {
    for (const std::string &name : names)
      std::ofstream(folder / name) << "x";
  }
  std::vector<std::string> of(const std::string &name) const {
    std::vector<std::string> names;
    for (const std::string &file :
         PhFileSequence::of((folder / name).string()).files)
      names.push_back(fs::path(file).filename().string());
    return names;
  }
};

TEST_F(PhFileSequenceTest, GoesByTheNumbers) {
  make({"smoke.0002.vdb", "smoke.0010.vdb", "smoke.0001.vdb", "fire.0001.vdb",
        "smoke.0003.bgeo", "smoke.vdb", "smoke.00004.vdb"});
  const std::vector<std::string> all = {"smoke.0001.vdb", "smoke.0002.vdb",
                                        "smoke.0010.vdb"};
  EXPECT_EQ(of("smoke.0001.vdb"), all);
  EXPECT_EQ(of("smoke.0010.vdb"), all) << "whichever of them is asked for";
  EXPECT_EQ(of("fire.0001.vdb"), std::vector<std::string>{"fire.0001.vdb"});
  EXPECT_EQ(of("smoke.vdb"), std::vector<std::string>{"smoke.vdb"});
  EXPECT_TRUE(of("none.0001.vdb").empty());
}

TEST_F(PhFileSequenceTest, SortsNumbersWithoutZeros) {
  std::vector<std::string> names;
  for (int i = 8; i <= 19; ++i)
    names.push_back(std::format("f{}.vdb", i));
  make(names);
  EXPECT_EQ(of("f12.vdb"), names) << "9 before 10";
}

TEST_F(PhFileSequenceTest, AFewOfAKindAreNotOne) {
  make({"cloud_1.vdb", "cloud_2.vdb", "cloud_3.vdb", "cloud_20270101120000.vdb",
        "cloud_20270101120001.vdb"});
  EXPECT_EQ(of("cloud_2.vdb"), std::vector<std::string>{"cloud_2.vdb"});
  EXPECT_EQ(of("cloud_20270101120000.vdb").size(), 1u) << "a date";
}

} // namespace
