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

#endif
