#include <scripting/PhScriptOutput.hpp>
#include "PhLogCapture.hpp"

#include <string>

#include <gtest/gtest.h>

TEST(PhScriptOutputTest, AssemblesFragmentsIntoOneLine) {
  auto sink = installSink();
  PhScriptOutput output("python");

  // How print() actually arrives: the text and its newline are separate writes.
  output.write(PhScriptOutput::Stream::Out, "hello");
  EXPECT_TRUE(sink->lines.empty()) << "logged before the line was finished";

  output.write(PhScriptOutput::Stream::Out, " world");
  output.write(PhScriptOutput::Stream::Out, "\n");

  ASSERT_EQ(sink->lines.size(), 1u);
  EXPECT_EQ(sink->lines.front(), "[python] hello world");
}

TEST(PhScriptOutputTest, SplitsAChunkOfSeveralLines) {
  auto sink = installSink();
  PhScriptOutput output("csharp");

  output.write(PhScriptOutput::Stream::Out, "one\ntwo\r\nthree\n");

  ASSERT_EQ(sink->lines.size(), 3u);
  EXPECT_EQ(sink->lines[0], "[csharp] one");
  // A Windows line ending leaves no carriage return behind.
  EXPECT_EQ(sink->lines[1], "[csharp] two");
  EXPECT_EQ(sink->lines[2], "[csharp] three");
}

TEST(PhScriptOutputTest, FlushEmitsAnUnfinishedLine) {
  auto sink = installSink();
  PhScriptOutput output("python");

  // A script that never wrote a newline must not lose its last words.
  output.write(PhScriptOutput::Stream::Out, "no newline here");
  EXPECT_TRUE(sink->lines.empty());

  output.flush();
  ASSERT_EQ(sink->lines.size(), 1u);
  EXPECT_EQ(sink->lines.front(), "[python] no newline here");

  // And nothing is emitted twice.
  output.flush();
  EXPECT_EQ(sink->lines.size(), 1u);
}

TEST(PhScriptOutputTest, KeepsTheStreamsApart) {
  auto sink = installSink();
  PhScriptOutput output("python");

  // Interleaved writes must not splice one stream's text into the other's line.
  output.write(PhScriptOutput::Stream::Out, "out-part");
  output.write(PhScriptOutput::Stream::Error, "err-part");
  output.write(PhScriptOutput::Stream::Out, "-done\n");
  output.write(PhScriptOutput::Stream::Error, "-done\n");

  ASSERT_EQ(sink->lines.size(), 2u);
  EXPECT_EQ(sink->lines[0], "[python] out-part-done");
  EXPECT_EQ(sink->lines[1], "[python] err-part-done");
}

TEST(PhScriptOutputTest, DropsBlankLines) {
  auto sink = installSink();
  PhScriptOutput output("python");

  // A bare print() says nothing worth an entry.
  output.write(PhScriptOutput::Stream::Out, "\n\n");
  EXPECT_TRUE(sink->lines.empty());
}
