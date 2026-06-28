#include "PhProcess.hpp"
#include <gtest/gtest.h>
#include <string>

// POSIX-only for now (Windows PhProcess is a stub).
#if !defined(_WIN32)

TEST(PhProcess, RoundTripLineThroughCat) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("cat", {}));

  ASSERT_TRUE(proc.writeLine("hello"));
  std::string line;
  ASSERT_TRUE(proc.readLine(line));
  EXPECT_EQ(line, "hello");

  ASSERT_TRUE(proc.writeLine("world"));
  ASSERT_TRUE(proc.readLine(line));
  EXPECT_EQ(line, "world");

  proc.closeStdin();
  proc.wait();
}

TEST(PhProcess, EnvSetAndUnset) {
  PhProcess proc;
  // Print FOO (set) and BAR (unset -> empty) on two lines.
  ASSERT_TRUE(proc.start("sh", {"-c", "printf '%s\\n%s\\n' \"$FOO\" \"$BAR\""},
                         {{"FOO", "bar"}}, {"BAR"}));

  std::string foo, bar;
  ASSERT_TRUE(proc.readLine(foo));
  ASSERT_TRUE(proc.readLine(bar));
  EXPECT_EQ(foo, "bar");
  EXPECT_EQ(bar, ""); // BAR removed from the child env
  proc.wait();
}

TEST(PhProcess, ReadLineFalseAfterExit) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("sh", {"-c", "printf 'one\\n'"}));
  std::string line;
  ASSERT_TRUE(proc.readLine(line));
  EXPECT_EQ(line, "one");
  EXPECT_FALSE(proc.readLine(line)); // EOF
  proc.wait();
}

#endif
