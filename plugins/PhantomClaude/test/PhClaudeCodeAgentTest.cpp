#include "PhClaudeCodeAgent.hpp"

#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "network/PhHttpClient.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

// POSIX-only (PhProcess is a stub on Windows).
#if !defined(_WIN32)

namespace {
// This process's own: ctest runs these tests side by side, and the stubs
// record what they were given next to themselves.
std::filesystem::path scratch() {
  static const struct Folder {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("ph-claude-test-" + std::to_string(::getpid()));
    Folder() { std::filesystem::create_directories(path); }
    ~Folder() {
      std::error_code ignored;
      std::filesystem::remove_all(path, ignored);
    }
  } folder;
  return folder.path;
}

// A stub that mimics Claude Code's stream-json: reads one input line, then
// emits an assistant text block followed by a success result.
std::string writeFakeClaude() {
  namespace fs = std::filesystem;
  const std::string path = (scratch() / "ph-fake-claude.sh").string();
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

// Streams its reply as partial messages, uses a tool, and records the command
// line it was started with (one argument per line) next to itself.
std::string writeStreamingClaude() {
  namespace fs = std::filesystem;
  const std::string path = (scratch() / "ph-streaming-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "printf '%s\\n' \"$@\" > \"$0.args\"\n"
         "pwd > \"$0.cwd\"\n"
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
  const std::string path = (scratch() / "ph-recording-claude.sh").string();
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
  const std::string path = (scratch() / "ph-silent-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\nread x\nexec sleep 30\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

// Ends without reading its message: says `said` and exits with `code`.
std::string writeEndingClaude(const std::string &said, int code) {
  namespace fs = std::filesystem;
  const std::string path = (scratch() / "ph-ending-claude.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\ncat >&2 <<'END'\n"
      << said << "\nEND\nexit " << code << "\n";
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

TEST(PhClaudeCodeAgent, StreamsTextOnceAndPairsToolsById) {
  PhClaudeCodeAgent agent;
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

TEST(PhClaudeCodeAgent, ResumesTheSavedConversation) {
  const std::string program = writeStreamingClaude();
  PhClaudeCodeAgent agent;
  agent.setProgram(program);
  agent.restoreState(PhArchive::object({{"sessionId", "s-7"}}));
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

// Claude Code as itself for the panel: its prompt, tools and settings, in the
// project. An agent that is someone else (a graph's character) brings none of
// them, and runs where no project's CLAUDE.md is found.
TEST(PhClaudeCodeAgent, ReplacesItsOwnAgentWhenTold) {
  namespace fs = std::filesystem;
  const std::string program = writeStreamingClaude();
  const fs::path project = scratch() / "ph-claude-project";
  fs::create_directories(project);
  PhClaudeCodeAgent agent;
  agent.setProgram(program);
  agent.setWorkingDirectory(project.string());
  agent.setSystemPrompt("You are Mimi.");
  agent.runTurn("hi", nullptr);
  auto args = readLines(program + ".args");
  auto has = [&](const std::string &flag) {
    return std::find(args.begin(), args.end(), flag) != args.end();
  };
  auto ranIn = [&] { return fs::canonical(readLines(program + ".cwd").at(0)); };
  EXPECT_TRUE(has("--append-system-prompt"));
  EXPECT_FALSE(has("--system-prompt"));
  EXPECT_FALSE(has("--tools"));
  EXPECT_FALSE(has("--setting-sources"));
  EXPECT_EQ(ranIn(), fs::canonical(project));

  agent.setReplacesBuiltInAgent(true);
  agent.runTurn("hi again", nullptr);
  args = readLines(program + ".args");
  EXPECT_TRUE(has("--system-prompt"));
  EXPECT_FALSE(has("--append-system-prompt"));
  for (const char *flag : {"--tools", "--setting-sources"}) {
    auto it = std::find(args.begin(), args.end(), flag);
    ASSERT_NE(it, args.end()) << flag;
    ASSERT_NE(it + 1, args.end()) << flag;
    EXPECT_EQ(*(it + 1), "") << flag;
  }
  EXPECT_NE(ranIn(), fs::canonical(project));
  EXPECT_EQ(ranIn().filename(), "phantom-agent");
}

TEST(PhClaudeCodeAgent, CancelEndsTheTurnWithoutAnError) {
  PhClaudeCodeAgent agent;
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

TEST(PhClaudeCodeAgent, SaysWhyItEnded) {
  const auto errorsOf = [](const std::string &program) {
    PhClaudeCodeAgent agent;
    agent.setProgram(program);
    std::vector<std::string> errors;
    // More than a pipe holds: the write fails once the program has ended.
    agent.runTurn(std::string(1 << 20, 'x'), [&](const PhAgentEvent &e) {
      if (e.type == PhAgentEvent::Type::Error)
        errors.push_back(e.text);
    });
    return errors;
  };
  using Errors = std::vector<std::string>;
  EXPECT_EQ(errorsOf(writeEndingClaude("error: unknown option '--new'", 1)),
            Errors{"Claude Code exited with code 1: "
                   "error: unknown option '--new'"});
  EXPECT_EQ(errorsOf(writeEndingClaude("", 0)),
            Errors{"Claude Code exited without completing the turn"});
  // As it answers when it did not get as far as the message.
  EXPECT_EQ(errorsOf(writeEndingClaude(
                R"({"type":"result","subtype":"error_during_execution",)"
                R"("is_error":true,"errors":["Not signed in"]})",
                1)),
            Errors{"Not signed in"});
}

TEST(PhClaudeCodeAgent, ForgetsAConversationThatIsGone) {
  const char *text = "No conversation found with session ID: s-7";
  // As a version that names the reason answers, one that does not, and one
  // that only prints it.
  const std::string result =
      R"({"type":"result","subtype":"error_during_execution",)"
      R"("is_error":true,"session_id":"s-7","errors":[")";
  for (const std::string &said :
       {result + R"(gone"],"startup_failure_reason":)"
                 R"("resume_target_not_found"})",
        result + text + R"("]})", std::string(text)}) {
    PhClaudeCodeAgent agent;
    agent.setProgram(writeEndingClaude(said, 1));
    agent.restoreState(PhArchive::object({{"sessionId", "s-7"}}));
    std::vector<std::string> errors;
    const auto note = [&](const PhAgentEvent &e) {
      if (e.type == PhAgentEvent::Type::Error)
        errors.push_back(e.text);
    };
    agent.runTurn("hi", note);
    ASSERT_EQ(errors.size(), 1u) << said;
    EXPECT_NE(errors[0].find("starts a new one"), std::string::npos)
        << errors[0];
    EXPECT_TRUE(agent.saveState().isNull()) << said;

    // The next one does.
    errors.clear();
    const std::string program = writeStreamingClaude();
    agent.setProgram(program);
    agent.runTurn("hi again", note);
    EXPECT_TRUE(errors.empty()) << errors[0];
    const auto args = readLines(program + ".args");
    EXPECT_EQ(std::find(args.begin(), args.end(), "--resume"), args.end());
    EXPECT_EQ(agent.saveState().value("sessionId", std::string()), "s-42");
  }

  // Any other failure leaves it as it is.
  PhClaudeCodeAgent agent;
  agent.setProgram(writeEndingClaude("out of memory", 3));
  agent.restoreState(PhArchive::object({{"sessionId", "s-7"}}));
  agent.runTurn("hi", nullptr);
  EXPECT_EQ(agent.saveState().value("sessionId", std::string()), "s-7");
}

TEST(PhClaudeCodeAgent, ParsesStreamJsonTurn) {
  PhClaudeCodeAgent agent;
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

// An attached picture is sent as a picture; a file is sent as text in the
// message, which is all a CLI without image input could take anyway.
TEST(PhClaudeCodeAgent, SendsAttachmentsWithTheMessage) {
  const std::string program = writeRecordingClaude();
  PhClaudeCodeAgent agent;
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
  bool ok = false;
  const PhArchive sent = PhArchive::fromJson(line, &ok);
  ASSERT_TRUE(ok) << line;
  const PhArchive &content = sent["message"]["content"];
  ASSERT_EQ(content.size(), 3u);
  EXPECT_EQ(content[0]["type"], "text");
  EXPECT_NE(content[0]["text"].asString().find("remember the milk"),
            std::string::npos);
  EXPECT_NE(content[0]["text"].asString().find("notes.txt"), std::string::npos);
  EXPECT_EQ(content[1]["type"], "image");
  EXPECT_EQ(content[1]["source"]["media_type"], "image/png");
  EXPECT_EQ(content[1]["source"]["data"], "iVBORw0");
  EXPECT_EQ(content[2]["type"], "document");
  EXPECT_EQ(content[2]["title"], "plan.pdf");
  EXPECT_EQ(content[2]["source"]["media_type"], "application/pdf");
}

// What an LLM node asks: its prompt and the whole conversation, with nothing
// left in Claude Code's list of sessions.
TEST(PhClaudeCodeAgent, CompletesAConversationWithItsPrompt) {
  PhAiRequest request;
  request.model = "haiku";
  request.messages = {{PhAiRole::System, "Be brief."},
                      {PhAiRole::User, "One?"},
                      {PhAiRole::Assistant, "Two."},
                      {PhAiRole::User, "Three?"}};
  const std::string streaming = writeStreamingClaude();
  PhClaudeCodeAgent agent;
  agent.setProgram(streaming);
  std::string streamed;
  const auto reply =
      agent.complete(request, [&](const std::string &t) { streamed += t; });
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(reply.message.content, "Hello");
  EXPECT_EQ(streamed, "Hello");
  const auto args = readLines(streaming + ".args");
  const auto follows = [&](const std::string &option) {
    const auto it = std::find(args.begin(), args.end(), option);
    return it == args.end() || std::next(it) == args.end() ? std::string()
                                                           : *std::next(it);
  };
  EXPECT_EQ(follows("--append-system-prompt"), "Be brief.");
  EXPECT_EQ(follows("--model"), "haiku");
  EXPECT_NE(std::find(args.begin(), args.end(), "--no-session-persistence"),
            args.end());

  const std::string recording = writeRecordingClaude();
  PhClaudeCodeAgent recorded;
  recorded.setProgram(recording);
  recorded.complete(request);
  const auto sent = PhArchive::fromJson(readLines(recording + ".input").at(0));
  EXPECT_EQ(sent["message"]["content"][0]["text"],
            "user: One?\n\nassistant: Two.\n\nuser: Three?");
}

// Claude Code asks its --permission-prompt-tool before a tool runs. That tool
// is the agent's own: listed only for its requests, it reads straight through
// and asks the panel about edits, and answers in Claude Code's decision shape.
TEST(PhClaudeCodeAgent, ServesItsPermissionPromptToItsOwnRequests) {
  const std::string program = writeStreamingClaude();
  PhMcpServer server;
  using Json = PhArchive;
  server.catalog().add({"read_probe", "", Json::object({{"type", "object"}}),
                        [](const Json &) { return Json::object(); }, true});
  server.catalog().add({"write_probe", "", Json::object({{"type", "object"}}),
                        [](const Json &) { return Json::object(); }});

  PhClaudeCodeAgent agent;
  agent.setProgram(program);
  agent.setMcpServer(&server);
  std::vector<std::string> asked;
  agent.setApprovalCallback([&](const PhAgentToolUse &use) {
    asked.push_back(use.name);
    return false;
  });
  agent.runTurn("hi", nullptr);

  const auto args = readLines(program + ".args");
  auto after = [&](const std::string &flag) {
    auto it = std::find(args.begin(), args.end(), flag);
    return it != args.end() && it + 1 != args.end() ? *(it + 1) : std::string();
  };
  EXPECT_EQ(after("--permission-prompt-tool"),
            "mcp__phantom__approve_tool_use");
  EXPECT_EQ(after("--allowedTools"), "mcp__phantom__read_probe");
  std::ifstream configFile(after("--mcp-config"));
  const std::string configText{std::istreambuf_iterator<char>(configFile), {}};
  bool ok = false;
  const Json config = Json::fromJson(configText, &ok);
  ASSERT_TRUE(ok) << configText;
  const Json &phantom = config["mcpServers"]["phantom"];

  PhHttpClient client("http://127.0.0.1:" + std::to_string(server.httpPort()));
  PhHttpClient::Headers headers;
  for (const auto &[name, value] : phantom["headers"].members())
    headers.emplace_back(name, value.asString());
  auto post = [&](const Json &message, const PhHttpClient::Headers &with) {
    auto res = client.post("/mcp", message.toJson(), "application/json", with);
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::fromJson(res.body);
  };
  auto listsPrompt = [](const Json &res) {
    for (const auto &tool : res["result"]["tools"].elements())
      if (tool["name"] == "approve_tool_use")
        return true;
    return false;
  };
  const Json list =
      Json::object({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}});
  EXPECT_FALSE(listsPrompt(post(list, {})));
  EXPECT_TRUE(listsPrompt(post(list, headers)));

  auto decide = [&](const std::string &tool) {
    const Json call =
        post(Json::object(
                 {{"jsonrpc", "2.0"},
                  {"id", 2},
                  {"method", "tools/call"},
                  {"params",
                   Json::object({{"name", "approve_tool_use"},
                                 {"arguments",
                                  Json::object({{"tool_name", tool},
                                                {"input", Json::object()},
                                                {"tool_use_id", "tu"}})}})}}),
             headers);
    const Json decision =
        Json::fromJson(call["result"]["content"][0]["text"].asString());
    return decision["behavior"];
  };
  EXPECT_EQ(decide("mcp__phantom__read_probe"), "allow");
  EXPECT_EQ(decide("mcp__phantom__write_probe"), "deny");
  EXPECT_EQ(decide("Bash"), "deny");
  EXPECT_EQ(asked, (std::vector<std::string>{"write_probe", "Bash"}));
  server.stop();
}

#endif
