#include <PhScriptingLanguage.hpp>
#include <PhScriptingServer.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>

namespace {

class TestLanguage : public PhScriptingLanguage {
public:
  const std::string &getName() override { return _name; }
  const std::string &getExtension() override { return _extension; }

  void executeString(const std::string &code) override {
    lastCode = code;
    if (code == "fail")
      throw std::runtime_error("requested failure");
  }

  PhScriptResult runStringWithContext(const std::string &code,
                                      const PhScriptContext &context) override {
    lastContext = context;
    return PhScriptingLanguage::runStringWithContext(code, context);
  }

  void executeFile(const std::string &path) override {
    lastPath = path;
    if (path.ends_with("fail.test"))
      throw std::runtime_error("file failure");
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
