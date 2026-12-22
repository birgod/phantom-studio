#include "os/PhProcess.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>

#include <gtest/gtest.h>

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

// SIGPIPE would end this process here.
TEST(PhProcess, WritingToOneThatEndedFails) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("sh", {"-c", "exit 0"}));
  proc.wait();
  EXPECT_FALSE(proc.writeLine("anyone?"));
}

// Ignored here, the signal is still the child's to end a pipeline by.
TEST(PhProcess, APipelineInTheChildEndsQuietly) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("sh", {"-c", "yes | head -n 1"}));
  std::string line;
  ASSERT_TRUE(proc.readLine(line));
  EXPECT_EQ(line, "y");
  EXPECT_FALSE(proc.readLine(line)) << line;
  EXPECT_EQ(proc.wait(), 0);
}

#endif

// A group ends with its grandchildren. The grandchild holds the output pipe
// open, so reading only reaches its end once the grandchild is gone too.
TEST(PhProcess, TerminatingAGroupEndsItsGrandchildren) {
  PhProcess proc;
  proc.setProcessGroup(true);
#if defined(_WIN32)
  // cmd runs ping as its child: ping is the grandchild here.
  ASSERT_TRUE(proc.start("cmd", {"/d", "/c", "ping -n 30 127.0.0.1"}));
#else
  ASSERT_TRUE(proc.start(
      "sh", {"-c", "(while :; do echo tick; sleep 0.1; done) & wait"}));
#endif
  std::string line;
  ASSERT_TRUE(proc.readLine(line)); // the grandchild is running
  proc.terminate();

  auto drained = std::async(std::launch::async, [&proc] {
    std::string rest;
    while (proc.readLine(rest)) {
    }
  });
  EXPECT_EQ(drained.wait_for(std::chrono::seconds(10)),
            std::future_status::ready);
  proc.wait();
}

// A line is the text without its terminator, whichever one the program wrote:
// every Windows tool ends lines with "\r\n", and the '\r' used to come back as
// the line's last character. Both readers, since they split separately.
TEST(PhProcess, ALineEndsBeforeACarriageReturn) {
  PhProcess proc;
#if defined(_WIN32)
  // cmd's echo writes "\r\n"; the second has no space before &&, or it would
  // be part of the text.
  ASSERT_TRUE(proc.start("cmd", {"/d", "/c", "echo one&& echo two"}));
#else
  ASSERT_TRUE(proc.start("sh", {"-c", "printf 'one\\r\\ntwo\\r\\n'"}));
#endif
  std::string line;
  ASSERT_TRUE(proc.readLine(line));
  EXPECT_EQ(line, "one");
  ASSERT_TRUE(proc.readLineFor(line, std::chrono::seconds(10)));
  EXPECT_EQ(line, "two");
  proc.wait();
}

#if !defined(_WIN32)
// A program may write a line in pieces, with time between them.
TEST(PhProcess, WaitsForTheRestOfALine) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("sh", {"-c", "printf on; sleep 0.2; printf 'e\\ntw'; "
                                      "sleep 0.2; printf o"}));
  std::string line;
  EXPECT_FALSE(proc.readLineFor(line, std::chrono::milliseconds(50)));
  ASSERT_TRUE(proc.readLineFor(line, std::chrono::seconds(10)));
  EXPECT_EQ(line, "one");
  ASSERT_TRUE(proc.readLineFor(line, std::chrono::seconds(10)));
  EXPECT_EQ(line, "two");
  EXPECT_FALSE(proc.readLineFor(line, std::chrono::seconds(10)));
  proc.wait();
}
#endif

// What it is given is UTF-8, on Windows whatever the machine's own code page.
TEST(PhProcess, AProgramRunsInAFolderNamedInJapanese) {
  const std::filesystem::path folder =
      std::filesystem::temp_directory_path() / "PhProcessTest" / "動き";
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  PhProcess proc;
#if defined(_WIN32)
  ASSERT_TRUE(
      proc.start("cmd", {"/d", "/c", "mkdir 回る"}, {}, {}, folder.string()));
#else
  ASSERT_TRUE(proc.start("sh", {"-c", "mkdir 回る"}, {}, {}, folder.string()));
#endif
  EXPECT_EQ(proc.wait(), 0);
  EXPECT_TRUE(std::filesystem::is_directory(folder / "回る"));
}

// Windows refuses others a file that is open for writing, and a child that got
// the handle along with its own keeps it open.
TEST(PhProcess, AFileOpenWhenItStartsIsNotHeldByIt) {
  const auto file =
      std::filesystem::temp_directory_path() / "PhProcessTest-open-file.txt";
  std::ofstream out(file);
  ASSERT_TRUE(out);
  PhProcess proc;
#if defined(_WIN32)
  ASSERT_TRUE(proc.start("cmd", {"/d", "/c", "ping -n 30 127.0.0.1"}));
#else
  ASSERT_TRUE(proc.start("sleep", {"30"}));
#endif
  out.close();
  std::error_code error;
  EXPECT_TRUE(std::filesystem::remove(file, error)) << error.message();
  EXPECT_TRUE(proc.isRunning());
  proc.terminate();
}

// Where the build machine had it, while that is here; else what PATH has.
TEST(PhProcess, FindsAProgramWhereverItIsNow) {
#if defined(_WIN32)
  const std::string name = "cmd";
#else
  const std::string name = "sh";
#endif
  const std::string found = PhProcess::findProgram(name);
  EXPECT_TRUE(std::filesystem::path(found).is_absolute()) << found;
  EXPECT_EQ(PhProcess::findProgram(name, "/no/such/folder/sh"), found);
  EXPECT_EQ(PhProcess::findProgram("another", found), found);
  EXPECT_EQ(PhProcess::findProgram("no-such-program"), "no-such-program");
}

// Only a running process can be asked to stop.
TEST(PhProcess, NothingRunningIsNotInterrupted) {
  PhProcess proc;
  EXPECT_FALSE(proc.interrupt());
}

#if defined(_WIN32)
// Windows has nothing to ask a program that does not listen with: interrupt()
// says so, and leaves it running for terminate() to end.
TEST(PhProcess, AProgramThatDoesNotListenIsNotInterrupted) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("cmd", {"/d", "/c", "ping -n 30 127.0.0.1"}));
  std::string line;
  ASSERT_TRUE(proc.readLine(line));
  EXPECT_FALSE(proc.interrupt());
  EXPECT_TRUE(proc.isRunning());
  proc.terminate();
  proc.wait();
}
#else
// SIGTERM: what a program ends on unless it handles it.
TEST(PhProcess, InterruptingEndsAProgramThatDoesNotHandleIt) {
  PhProcess proc;
  ASSERT_TRUE(proc.start("sleep", {"30"}));
  EXPECT_TRUE(proc.interrupt());
  int code = 0;
  EXPECT_TRUE(proc.waitForFinished(std::chrono::seconds(10), code));
}
#endif
