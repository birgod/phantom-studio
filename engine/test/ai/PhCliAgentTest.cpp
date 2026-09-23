#include "PhCliAgent.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

// POSIX-only (PhProcess is a stub on Windows).
#if !defined(_WIN32)

namespace {
// A stub that mimics Claude Code's stream-json: reads one input line, then
// emits an assistant text block followed by a success result.
std::string writeFakeClaude() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-fake-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "read x\n"
         "printf '%s\\n' "
         "'{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":"
         "\"text\","
         "\"text\":\"fake reply\"}]}}' "
         "'{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,"
         "\"result\":\"fake reply\"}'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

std::string writeFakeCodex() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-fake-codex.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "printf '%s\\n' "
         "'{\"type\":\"thread.started\",\"thread_id\":\"fake\"}' "
         "'{\"type\":\"turn.started\"}' "
         "'{\"type\":\"item.completed\",\"item\":{\"id\":\"item_1\","
         "\"type\":\"agent_message\",\"text\":\"codex reply\"}}' "
         "'{\"type\":\"turn.completed\"}'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

std::string writeFailingCodex() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-failing-codex.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "echo \"unexpected argument\" >&2\n"
         "exit 2\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

std::string writeFakeAntigravity() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-fake-antigravity.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "read -r line\n"
         "printf '%s\\n' "
         "'{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
         "\"response\":\"antigravity reply\"}}'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}
// Streams its reply as partial messages, uses a tool, and records the command
// line it was started with (one argument per line) next to itself.
std::string writeStreamingClaude() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-streaming-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "printf '%s\\n' \"$@\" > \"$0.args\"\n"
         "while read x; do\n"
         "printf '%s\\n' "
         "'{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"s-42\"}' "
         "'{\"type\":\"stream_event\",\"event\":{\"type\":\"message_start\"}}' "
         "'{\"type\":\"stream_event\",\"event\":{\"type\":"
         "\"content_block_delta\",\"delta\":{\"type\":\"text_delta\","
         "\"text\":\"Hel\"}}}' "
         "'{\"type\":\"stream_event\",\"event\":{\"type\":"
         "\"content_block_delta\",\"delta\":{\"type\":\"text_delta\","
         "\"text\":\"lo\"}}}' "
         "'{\"type\":\"assistant\",\"message\":{\"usage\":{\"input_tokens\":"
         "10,\"cache_read_input_tokens\":90},\"content\":[{\"type\":\"text\","
         "\"text\":\"Hello\"},{\"type\":\"tool_use\",\"id\":\"tu1\","
         "\"name\":\"mcp__phantom__object_describe\",\"input\":{}}]}}' "
         "'{\"type\":\"user\",\"message\":{\"content\":[{\"type\":"
         "\"tool_result\",\"tool_use_id\":\"tu1\",\"content\":\"[]\"}]}}' "
         "'{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,"
         "\"usage\":{\"output_tokens\":7}}'\n"
         "done\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

// Records the message envelope it is handed, then answers.
std::string writeRecordingClaude() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-recording-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         // -r: without it the shell eats the JSON's own backslashes.
         "read -r line\n"
         "printf '%s' \"$line\" > \"$0.input\"\n"
         "printf '%s\\n' "
         "'{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false}'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

std::string writeSilentClaude() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-silent-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\nread x\nexec sleep 30\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

std::vector<std::string> readLines(const std::string &path) {
  std::ifstream in(path);
  std::vector<std::string> lines;
  for (std::string line; std::getline(in, line);)
    lines.push_back(line);
  return lines;
}
} // namespace

TEST(PhCliAgent, StreamsTextOnceAndPairsToolsById) {
  PhCliAgent agent;
  agent.setProgram(writeStreamingClaude());

  std::string deltas;
  int wholeTexts = 0;
  std::string callId, callName, resultId;
  int contextTokens = 0, outputTokens = 0;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    switch (e.type) {
    case PhAgentEvent::Type::AssistantDelta:
      deltas += e.text;
      break;
    case PhAgentEvent::Type::AssistantText:
      ++wholeTexts;
      break;
    case PhAgentEvent::Type::ToolCall:
      callId = e.toolId;
      callName = e.toolName;
      break;
    case PhAgentEvent::Type::ToolResult:
      resultId = e.toolId;
      break;
    case PhAgentEvent::Type::Usage:
      contextTokens = e.contextTokens;
      outputTokens = e.outputTokens;
      break;
    default:
      break;
    }
  });

  EXPECT_EQ(deltas, "Hello");
  EXPECT_EQ(wholeTexts, 0); // the finished message does not repeat it
  EXPECT_EQ(callName, "object_describe");
  EXPECT_EQ(callId, "tu1");
  EXPECT_EQ(resultId, "tu1");
  EXPECT_EQ(contextTokens, 100);
  EXPECT_EQ(outputTokens, 7);
  EXPECT_EQ(agent.saveState().value("sessionId", std::string()), "s-42");
}

TEST(PhCliAgent, ResumesTheSavedConversation) {
  const std::string program = writeStreamingClaude();
  PhCliAgent agent;
  agent.setProgram(program);
  agent.restoreState({{"sessionId", "s-7"}});
  agent.setModel("opus");
  agent.runTurn("hi", nullptr);

  const auto args = readLines(program + ".args");
  auto after = [&](const std::string &flag) {
    auto it = std::find(args.begin(), args.end(), flag);
    return it != args.end() && it + 1 != args.end() ? *(it + 1) : std::string();
  };
  EXPECT_EQ(after("--resume"), "s-7");
  EXPECT_EQ(after("--model"), "opus");
  EXPECT_NE(std::find(args.begin(), args.end(), "--include-partial-messages"),
            args.end());
}

TEST(PhCliAgent, CancelEndsTheTurnWithoutAnError) {
  PhCliAgent agent;
  agent.setProgram(writeSilentClaude());

  bool error = false;
  std::thread canceller([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    agent.cancel();
  });
  const auto started = std::chrono::steady_clock::now();
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    error = error || e.type == PhAgentEvent::Type::Error;
  });
  canceller.join();

  EXPECT_FALSE(error);
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::seconds(5));
}

TEST(PhCliAgent, ParsesStreamJsonTurn) {
  PhCliAgent agent;
  agent.setProgram(writeFakeClaude());

  std::string text;
  bool done = false;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::AssistantText)
      text = e.text;
    else if (e.type == PhAgentEvent::Type::Done)
      done = true;
  });

  EXPECT_EQ(text, "fake reply");
  EXPECT_TRUE(done);
}

TEST(PhCliAgent, ParsesCodexJsonTurn) {
  PhCliAgent agent;
  PhCliAgentConfig config;
  config.protocol = PhCliAgentConfig::Protocol::CodexExecJson;
  config.program = "codex";
  agent.setConfig(config);
  agent.setProgram(writeFakeCodex());

  std::string text;
  bool done = false;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::AssistantText)
      text = e.text;
    else if (e.type == PhAgentEvent::Type::Done)
      done = true;
  });

  EXPECT_EQ(text, "codex reply");
  EXPECT_TRUE(done);
}

TEST(PhCliAgent, ReportsCodexNonJsonErrorOutput) {
  PhCliAgent agent;
  PhCliAgentConfig config;
  config.protocol = PhCliAgentConfig::Protocol::CodexExecJson;
  config.program = "codex";
  agent.setConfig(config);
  agent.setProgram(writeFailingCodex());

  std::string error;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::Error)
      error = e.text;
  });

  EXPECT_NE(error.find("Codex exited with code 2"), std::string::npos);
  EXPECT_NE(error.find("unexpected argument"), std::string::npos);
}

TEST(PhCliAgent, ParsesAntigravityStreamJsonTurn) {
  PhCliAgent agent;
  PhCliAgentConfig config;
  config.protocol = PhCliAgentConfig::Protocol::AntigravityStreamJson;
  config.program = "agy";
  agent.setConfig(config);
  agent.setProgram(writeFakeAntigravity());

  std::string text;
  bool done = false;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::AssistantText)
      text += e.text;
    else if (e.type == PhAgentEvent::Type::Done)
      done = true;
  });

  EXPECT_EQ(text, "antigravity reply");
  EXPECT_TRUE(done);
}

#endif

// An attached picture is sent as a picture; a file is sent as text in the
// message, which is all a CLI without image input could take anyway.
TEST(PhCliAgent, SendsAttachmentsWithTheMessage) {
  const std::string program = writeRecordingClaude();
  PhCliAgent agent;
  agent.setProgram(program);

  PhAgentAttachment image;
  image.kind = PhAgentAttachment::Kind::Image;
  image.name = "shot.png";
  image.mimeType = "image/png";
  image.base64 = "iVBORw0";
  PhAgentAttachment pdf;
  pdf.kind = PhAgentAttachment::Kind::Document;
  pdf.name = "plan.pdf";
  pdf.mimeType = "application/pdf";
  pdf.base64 = "JVBERi0=";
  PhAgentAttachment file;
  file.kind = PhAgentAttachment::Kind::Text;
  file.name = "notes.txt";
  file.text = "remember the milk";

  EXPECT_TRUE(agent.acceptsDocuments()); // Claude Code takes the API's blocks
  agent.runTurn(PhAgentTurn{"look", {image, file, pdf}}, nullptr);

  std::ifstream in(program + ".input");
  std::string line;
  std::getline(in, line);
  const auto sent = nlohmann::json::parse(line, nullptr, false);
  ASSERT_FALSE(sent.is_discarded()) << line;
  const auto content = sent["message"]["content"];
  ASSERT_EQ(content.size(), 3u);
  EXPECT_EQ(content[0]["type"], "text");
  EXPECT_NE(content[0]["text"].get<std::string>().find("remember the milk"),
            std::string::npos);
  EXPECT_NE(content[0]["text"].get<std::string>().find("notes.txt"),
            std::string::npos);
  EXPECT_EQ(content[1]["type"], "image");
  EXPECT_EQ(content[1]["source"]["media_type"], "image/png");
  EXPECT_EQ(content[1]["source"]["data"], "iVBORw0");
  EXPECT_EQ(content[2]["type"], "document");
  EXPECT_EQ(content[2]["title"], "plan.pdf");
  EXPECT_EQ(content[2]["source"]["media_type"], "application/pdf");
}
