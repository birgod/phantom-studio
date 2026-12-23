#include <scripting/PhScriptingLanguage.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>

#include <gtest/gtest.h>

namespace {

class TestLanguage : public PhScriptingLanguage {
public:
  const std::string &name() override { return _name; }
  const std::string &extension() override { return _extension; }

  PhScriptResult runString(const std::string &code) override {
    lastCode = code;
    if (code == "fail")
      return PhScriptResult::fail("requested failure");
    return PhScriptResult::ok();
  }

  PhScriptResult runStringWithContext(const std::string &code,
                                      const PhScriptContext &context) override {
    lastContext = context;
    return PhScriptingLanguage::runStringWithContext(code, context);
  }

  PhScriptResult runFile(const std::string &path) override {
    lastPath = path;
    if (path.ends_with("fail.test"))
      return PhScriptResult::fail("file failure");
    return PhScriptingLanguage::runFile(path);
  }

  PhScriptCompletionResult complete(const std::string &code,
                                    int64_t cursor) override {
    lastCode = code;
    PhScriptCompletion item;
    item.text = "helloWorld";
    item.replacementEnd = cursor;
    return PhScriptCompletionResult::ok({item});
  }

  std::string lastCode;
  std::string lastPath;
  PhScriptContext lastContext;

private:
  std::string _name = "test";
  std::string _extension = ".test";
};

} // namespace

TEST(PhScriptingServerTest, RunStringReturnsSuccess) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  PhScriptResult result = server.runString("hello", "test");
  EXPECT_TRUE(result.success);
  EXPECT_TRUE(result.diagnostic.empty());
  EXPECT_EQ(language->lastCode, "hello");
}

TEST(PhScriptingServerTest, RunStringReturnsFailure) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  PhScriptResult result = server.runString("fail", "test");
  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.diagnostic, "requested failure");
}

TEST(PhScriptingServerTest, RunStringReportsMissingLanguage) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  PhScriptResult result = server.runString("hello", "missing");
  EXPECT_FALSE(result.success);
  EXPECT_NE(result.diagnostic.find("missing"), std::string::npos);
}

TEST(PhScriptingServerTest, RunStringWithContextPassesValues) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  PhScriptContext context;
  context.setValue("answer", int64_t(42));
  context.setValue("label", "hello");

  PhScriptResult result = server.runStringWithContext("hello", "test", context);
  EXPECT_TRUE(result.success);
  EXPECT_EQ(language->lastCode, "hello");
  EXPECT_TRUE(language->lastContext.hasValue("answer"));
  EXPECT_EQ(language->lastContext.value("answer").toInteger(), 42);
  EXPECT_EQ(language->lastContext.value("label").toString(), "hello");
}

TEST(PhScriptingServerTest, CompletionIsTheLanguagesOwn) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  const PhScriptCompletionResult result =
      server.completeWithContext("hello", "test", 3, {});
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.items.size(), 1u);
  EXPECT_EQ(result.items.front().text, "helloWorld");
  EXPECT_EQ(result.items.front().replacementEnd, 3);
  EXPECT_EQ(language->lastCode, "hello");

  EXPECT_FALSE(server.completeWithContext("hello", "missing", 3, {}).success);
}

TEST(PhScriptingServerTest, LanguageForExtensionUsesRegisteredBackend) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  EXPECT_EQ(server.getLanguageForExtension(".test"), "test");
  EXPECT_EQ(server.getLanguageForExtension("TEST"), "test");
  EXPECT_EQ(server.getLanguageForPath("/tmp/script.test"), "test");
  // An extension no registered backend claims resolves to nothing, even for a
  // language the engine could plausibly host.
  EXPECT_TRUE(server.getLanguageForExtension(".py").empty());
  EXPECT_TRUE(server.getLanguageForExtension(".missing").empty());
}

TEST(PhScriptingServerTest, RegisteredLanguageInfosExposeExtensions) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  const auto names = server.registeredLanguages();
  ASSERT_EQ(names.size(), 1u);
  EXPECT_EQ(names.front(), "test");

  const auto infos = server.registeredLanguageInfos();
  ASSERT_EQ(infos.size(), 1u);
  EXPECT_EQ(infos.front().name, "test");
  EXPECT_EQ(infos.front().extension, ".test");
}

TEST(PhScriptingServerTest, RunFileUsesRegisteredLanguageExtension) {
  PhScriptingServer server;
  ASSERT_TRUE(server.initialize());

  auto language = std::make_shared<TestLanguage>();
  server.registerLanguage(language);

  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "phantom-script.test";
  {
    std::ofstream file(path);
    file << "hello";
  }

  PhScriptResult result = server.runFile(path.string());

  std::filesystem::remove(path);
  EXPECT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(language->lastPath, path.string());
}

TEST(PhScriptContextTest, ManagesNamedValues) {
  PhScriptContext context;
  EXPECT_TRUE(context.empty());
  EXPECT_EQ(context.size(), 0u);

  context.setValue("answer", int64_t(42));
  context.setValue("label", "hello");
  context.setValue("answer", int64_t(43));

  EXPECT_FALSE(context.empty());
  EXPECT_EQ(context.size(), 2u);
  EXPECT_TRUE(context.hasValue("answer"));
  EXPECT_EQ(context.value("answer").toInteger(), 43);

  const auto names = context.names();
  EXPECT_NE(std::find(names.begin(), names.end(), "answer"), names.end());
  EXPECT_NE(std::find(names.begin(), names.end(), "label"), names.end());

  EXPECT_TRUE(context.removeValue("label"));
  EXPECT_FALSE(context.hasValue("label"));
  EXPECT_FALSE(context.removeValue("missing"));
  context.clear();
  EXPECT_TRUE(context.empty());
}
