#include "PhCliAgent.hpp"
#include "PhAgentSession.hpp" // PhAgentEvent
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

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
         "printf '%s\\n' 'antigravity reply'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}
} // namespace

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

TEST(PhCliAgent, ParsesAntigravityPrintTurn) {
  PhCliAgent agent;
  PhCliAgentConfig config;
  config.protocol = PhCliAgentConfig::Protocol::AntigravityPrint;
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
