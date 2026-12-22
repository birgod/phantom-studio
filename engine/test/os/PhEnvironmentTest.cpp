#include "os/PhEnvironment.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

namespace {

constexpr const char *kName = "PH_ENVIRONMENT_TEST";

class PhEnvironmentTest : public ::testing::Test {
protected:
  void TearDown() override { PhEnvironment::unset(kName); }
};

} // namespace

TEST_F(PhEnvironmentTest, UnsetIsNone) {
  PhEnvironment::unset(kName);
  EXPECT_FALSE(PhEnvironment::get(kName));
}

TEST_F(PhEnvironmentTest, SetIsReadBack) {
  PhEnvironment::set(kName, "value");
  EXPECT_EQ(PhEnvironment::get(kName), "value");
  PhEnvironment::set(kName, "another");
  EXPECT_EQ(PhEnvironment::get(kName), "another");
}

TEST_F(PhEnvironmentTest, UnsetTakesItAway) {
  PhEnvironment::set(kName, "value");
  PhEnvironment::unset(kName);
  EXPECT_FALSE(PhEnvironment::get(kName));
}

TEST_F(PhEnvironmentTest, ToolFoldersComeAfterWhatIsOnThePathOnce) {
  const std::string before = PhEnvironment::get("PATH").value_or("");
  PhEnvironment::set("PATH", "first");
  PhEnvironment::addToolFolders();
  const std::string path = PhEnvironment::get("PATH").value_or("");
  PhEnvironment::addToolFolders();
  EXPECT_EQ(PhEnvironment::get("PATH"), path);
  PhEnvironment::set("PATH", before);
  EXPECT_TRUE(path.starts_with("first"));
  EXPECT_NE(path.find("/go/bin"), std::string::npos);
}

// Windows' C runtime keeps no empty variable, so none does here.
TEST_F(PhEnvironmentTest, EmptyIsUnset) {
  PhEnvironment::set(kName, "value");
  PhEnvironment::set(kName, "");
  EXPECT_FALSE(PhEnvironment::get(kName));
}

// On Windows through the wide copy: the narrow one is the ANSI code page.
TEST_F(PhEnvironmentTest, KeepsUtf8) {
  const std::string path = "C:/ユーザー/ファントム";
  PhEnvironment::set(kName, path);
  EXPECT_EQ(PhEnvironment::get(kName), path);
}

// What a library reads with getenv() sees it too.
TEST_F(PhEnvironmentTest, GetenvSeesIt) {
  PhEnvironment::set(kName, "value");
  const char *value = std::getenv(kName);
  ASSERT_NE(value, nullptr);
  EXPECT_STREQ(value, "value");
}

TEST_F(PhEnvironmentTest, AllListsIt) {
  PhEnvironment::set(kName, "C:/ユーザー");
  const auto all = PhEnvironment::all();
  const auto it = std::ranges::find(
      all, std::string(kName), &std::pair<std::string, std::string>::first);
  ASSERT_NE(it, all.end());
  EXPECT_EQ(it->second, "C:/ユーザー");
}
