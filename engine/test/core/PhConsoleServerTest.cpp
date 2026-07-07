#include <PhConsoleServer.hpp>
#include <PhConsoleSession.hpp>
#include <PhScriptingLanguage.hpp>
#include <PhScriptingServer.hpp>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace {

class ConsoleTestLanguage : public PhScriptingLanguage {
public:
  const std::string &getName() override { return _name; }
  const std::string &getExtension() override { return _extension; }

  void executeString(const std::string &code) override { lastCode = code; }
  void executeFile(const std::string &path) override { lastPath = path; }

  PhScriptResult runString(const std::string &code) override {
    lastCode = code;
    runCodes.push_back(code);
    if (code == "fail") {
      PhScriptResult result = PhScriptResult::fail("requested failure");
      result.error = "stderr";
      return result;
    }

    PhScriptResult result = PhScriptResult::ok();
    result.value = int64_t(42);
    result.output = "stdout:" + code;
    return result;
  }

  PhScriptResult runStringWithContext(const std::string &code,
                                      const PhScriptContext &context) override {
    lastContext = context;
    PhScriptResult result = runString(code);
    if (context.hasValue("answer"))
      result.value = context.value("answer");
    return result;
  }

  PhScriptCompletionResult complete(const std::string &code,
                                    int64_t cursor) override {
    lastCompletionCode = code;
    lastCompletionCursor = cursor;

    PhScriptCompletion first;
    first.text = "helloWorld";
    first.display = "helloWorld";
    first.kind = "symbol";
    first.replacementStart = 0;
    first.replacementEnd = cursor;

    return PhScriptCompletionResult::ok({first});
  }

  std::string lastCode;
  std::string lastPath;
  std::string lastCompletionCode;
  PhScriptContext lastContext;
  std::vector<std::string> runCodes;
  int64_t lastCompletionCursor = -1;

private:
  std::string _name = "test";
  std::string _extension = ".test";
};

struct ConsoleFixture {
  PhScriptingServer server;
  std::shared_ptr<ConsoleTestLanguage> language =
      std::make_shared<ConsoleTestLanguage>();

  ConsoleFixture() {
    EXPECT_TRUE(server.initialize());
    server.registerLanguage(language);
  }
};

} // namespace

TEST(PhConsoleSessionTest, SubmitStoresSuccessEntry) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");

  PhConsoleEntry entry = session.submit("hello");

  EXPECT_EQ(entry.sequence, 1u);
  EXPECT_EQ(entry.language, "test");
  EXPECT_EQ(entry.input, "hello");
  EXPECT_TRUE(entry.success);
  EXPECT_EQ(entry.value.toInteger(), 42);
  EXPECT_EQ(entry.output, "stdout:hello");
  EXPECT_TRUE(entry.error.empty());
  EXPECT_TRUE(entry.diagnostic.empty());
  EXPECT_EQ(fixture.language->lastCode, "hello");

  const auto entries = session.entries();
  ASSERT_EQ(entries.size(), 1u);
  EXPECT_EQ(entries.front().value.toInteger(), 42);
  EXPECT_EQ(entries.front().output, "stdout:hello");
  EXPECT_EQ(session.lastEntry().input, "hello");
}

TEST(PhConsoleSessionTest, SubmitStoresFailureEntry) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");

  PhConsoleEntry entry = session.submit("fail");

  EXPECT_EQ(entry.sequence, 1u);
  EXPECT_FALSE(entry.success);
  EXPECT_EQ(entry.error, "stderr");
  EXPECT_EQ(entry.diagnostic, "requested failure");
  EXPECT_EQ(session.lastEntry().diagnostic, "requested failure");
}

TEST(PhConsoleSessionTest, SubmitWithContextPassesValues) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");

  PhScriptContext context;
  context.setValue("answer", int64_t(64));

  PhConsoleEntry entry = session.submitWithContext("hello", context);

  EXPECT_TRUE(entry.success) << entry.diagnostic;
  EXPECT_EQ(entry.value.toInteger(), 64);
  EXPECT_EQ(fixture.language->lastContext.value("answer").toInteger(), 64);
  ASSERT_EQ(session.entries().size(), 1u);
  EXPECT_EQ(session.lastEntry().value.toInteger(), 64);
}

TEST(PhConsoleSessionTest, SubmitReportsMissingScriptingServer) {
  PhConsoleSession session;
  session.setLanguage("test");

  PhConsoleEntry entry = session.submit("hello");

  EXPECT_FALSE(entry.success);
  EXPECT_NE(entry.diagnostic.find("PhScriptingServer"), std::string::npos);
}

TEST(PhConsoleSessionTest, CompleteUsesScriptingLanguage) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");

  PhScriptCompletionResult result = session.complete("hello", 3);

  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.items.size(), 1u);
  EXPECT_EQ(result.items.front().text, "helloWorld");
  EXPECT_EQ(result.items.front().replacementEnd, 3);
  EXPECT_EQ(fixture.language->lastCompletionCode, "hello");
  EXPECT_EQ(fixture.language->lastCompletionCursor, 3);
}

TEST(PhConsoleSessionTest, PreludeRunsOnceBeforeSubmit) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");
  session.setPrelude("prelude");

  PhConsoleEntry first = session.submit("hello");
  ASSERT_TRUE(first.success) << first.diagnostic;
  ASSERT_EQ(fixture.language->runCodes.size(), 2u);
  EXPECT_EQ(fixture.language->runCodes[0], "prelude");
  EXPECT_EQ(fixture.language->runCodes[1], "hello");
  ASSERT_EQ(session.entries().size(), 1u);
  EXPECT_EQ(session.entries().front().input, "hello");

  PhConsoleEntry second = session.submit("again");
  ASSERT_TRUE(second.success) << second.diagnostic;
  ASSERT_EQ(fixture.language->runCodes.size(), 3u);
  EXPECT_EQ(fixture.language->runCodes[2], "again");
}

TEST(PhConsoleSessionTest, PreludeRunsBeforeCompletion) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");
  session.setPrelude("prelude");

  PhScriptCompletionResult result = session.complete("hello", 3);

  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(fixture.language->runCodes.size(), 1u);
  EXPECT_EQ(fixture.language->runCodes.front(), "prelude");
  EXPECT_TRUE(session.entries().empty());
  EXPECT_EQ(fixture.language->lastCompletionCode, "hello");
}

TEST(PhConsoleSessionTest, CompleteReportsMissingScriptingServer) {
  PhConsoleSession session;
  session.setLanguage("test");

  PhScriptCompletionResult result = session.complete("hello", -1);

  EXPECT_FALSE(result.success);
  EXPECT_NE(result.diagnostic.find("PhScriptingServer"), std::string::npos);
}

TEST(PhConsoleSessionTest, MaxEntriesTrimsOldestEntries) {
  ConsoleFixture fixture;
  PhConsoleSession session;
  session.setScriptingServer(&fixture.server);
  session.setLanguage("test");
  session.setMaxEntries(2);

  session.submit("one");
  session.submit("two");
  session.submit("three");

  const auto entries = session.entries();
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].sequence, 2u);
  EXPECT_EQ(entries[0].input, "two");
  EXPECT_EQ(entries[1].sequence, 3u);
  EXPECT_EQ(entries[1].input, "three");

  const PhConsoleSnapshot snapshot = session.snapshot();
  EXPECT_EQ(snapshot.entries.size(), 2u);
  EXPECT_EQ(snapshot.nextSequence, 4u);
}

TEST(PhConsoleServerTest, CreatesAndClosesSessions) {
  PhConsoleServer server;
  ASSERT_TRUE(server.initialize());

  auto first = server.createSession("main");
  auto duplicate = server.createSession("main");
  auto generated = server.createSession("");

  ASSERT_TRUE(first);
  EXPECT_EQ(first, duplicate);
  ASSERT_TRUE(generated);
  EXPECT_NE(generated->getId(), "main");

  EXPECT_EQ(server.getSession("main"), first);

  auto ids = server.sessionIds();
  ASSERT_EQ(ids.size(), 2u);
  EXPECT_NE(std::find(ids.begin(), ids.end(), "main"), ids.end());

  server.closeSession("main");
  EXPECT_FALSE(server.getSession("main"));
  EXPECT_EQ(server.sessionIds().size(), 1u);

  server.closeAllSessions();
  EXPECT_TRUE(server.sessionIds().empty());
}
