#include <PhLog.hpp>
#include <PhScriptOutput.hpp>

#include <gtest/gtest.h>
#include <mutex>
#include <spdlog/sinks/base_sink.h>
#include <string>
#include <vector>

namespace {

// Reads what actually reached the log, rather than a stand-in for it.
class CapturingSink : public spdlog::sinks::base_sink<std::mutex> {
public:
  std::vector<std::string> lines;

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    lines.emplace_back(msg.payload.data(), msg.payload.size());
  }
  void flush_() override {}
};

std::shared_ptr<CapturingSink> installSink() {
  auto sink = std::make_shared<CapturingSink>();
  PhLog::addSink(sink);
  return sink;
}

} // namespace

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
