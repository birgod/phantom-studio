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

  void executeFile(const std::string &path) override {
    lastPath = path;
    if (path.ends_with("fail.test"))
      throw std::runtime_error("file failure");
  }

  std::string lastCode;
  std::string lastPath;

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
