// Compiled into every plugin's test, where the plugin's types are registered:
// the engine's own test only sees the engine's.
#include "reflection/PhApiSnapshot.hpp"

#include <string>

#include <gtest/gtest.h>

TEST(PhPluginApiLint, EveryNameKeepsTheRules) {
  std::string found;
  for (const PhApiFinding &finding : phApiLint())
    found += "\n  " + finding.where + ": " + finding.rule;
  EXPECT_TRUE(found.empty()) << found;
}
