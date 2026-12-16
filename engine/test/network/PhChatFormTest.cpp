// The Web Page asset as a chat (Chat Trigger) and as a form (Form Trigger),
// each message or sending a run of its own workflow.

#include "PhEngine.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "os/PhFilePath.hpp"
#include "resource/network/PhWebPageResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/ai/PhChatTriggerNode.hpp"
#include "scene/graph/nodes/network/PhFormTriggerNode.hpp"
#include "scene/graph/nodes/text/PhFormatTextNode.hpp"
#include "scene/graph/nodes/time/PhDelayNode.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

// What `path` in the JSON `text` says; "<none>" when nothing is there.
std::string jsonAt(std::string_view text, std::string_view path) {
  const auto value = phValueFromJson(text);
  const auto found = value ? phValueAt(*value, path) : std::nullopt;
  return found ? phValueText(*found) : "<none>";
}

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

template <typename T> T *add(PhGraphScene &scene) {
  return static_cast<T *>(scene.addNode(std::make_shared<T>()));
}

void wire(PhGraphScene &scene, PhGraphNode *from, const char *output,
          PhGraphNode *to, const char *input) {
  ASSERT_NE(scene.connectByPortNames(from, output, to, input), nullptr)
      << from->getName() << "." << output << " -> " << to->getName() << "."
      << input;
}

class PhWebPageTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    page->setAddress("127.0.0.1");
    page->setPort(port);
    page->setPath("/page");
    scene.setExecution(PhGraphExecution::PerEvent);
  }
  void TearDown() override {
    scene.stop();
    while (page->isEnabled())
      page->disable();
    PhEngine::getInstance().getSubsystem<PhGraphRunServer>().clear();
  }

  bool playUntil(const std::function<bool()> &done,
                 std::chrono::milliseconds most = 20s) {
    const auto end = std::chrono::steady_clock::now() + most;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      scene.update(0.005);
      PhEngine::getInstance().update();
      std::this_thread::sleep_for(2ms);
    }
    return true;
  }

  void play() {
    scene.load();
    scene.start();
    page->enable();
    ASSERT_TRUE(playUntil([&] {
      return page->getStatus().message.starts_with("Serving");
    })) << page->getStatus().message;
  }

  PhHttpClient client() const {
    PhHttpClient c("http://127.0.0.1:" + std::to_string(port));
    c.setReadTimeout(20);
    return c;
  }

  // Waits on its own thread while the scene plays on this one.
  template <typename F> auto meanwhile(F call) {
    auto answer = std::async(std::launch::async, std::move(call));
    EXPECT_TRUE(playUntil(
        [&] { return answer.wait_for(0s) == std::future_status::ready; }));
    return answer.get();
  }

  std::shared_ptr<PhWebPageResource> page =
      std::make_shared<PhWebPageResource>();
  uint16_t port = freeTcpPort();
  PhGraphScene scene;
};

// "<session>: you said <message>", after a moment.
PhChatTriggerNode *echoChat(PhGraphScene &scene,
                            std::shared_ptr<PhWebPageResource> page) {
  scene.setName("Chat");
  auto *chat = add<PhChatTriggerNode>(scene);
  chat->setPage(page);
  chat->setTitle("Ask the docs");
  auto *wait = add<PhDelayNode>(scene);
  wait->setDelaySeconds(0.3);
  auto *format = add<PhFormatTextNode>(scene);
  format->setFormat("{{session}}: you said {{message}}");
  wire(scene, chat, "received", wait, "in");
  wire(scene, wait, "out", chat, "reply");
  wire(scene, chat, "message", format, "message");
  wire(scene, chat, "session", format, "session");
  wire(scene, format, "text", chat, "answer");
  return chat;
}

} // namespace

// ------------------------------------------------------------------- Chat

// Each message a run of its own, all at once, each sender its own answer.
TEST_F(PhWebPageTest, TenConversationsAtOnceAreAnsweredEach) {
  echoChat(scene, page);
  play();

  const auto start = std::chrono::steady_clock::now();
  std::vector<std::future<PhHttpClient::Response>> calls;
  for (int i = 0; i < 10; ++i)
    calls.push_back(std::async(std::launch::async, [this, i] {
      return client().post(
          "/page",
          std::format(R"({{"message":"hi {}","session":"s{}"}})", i, i),
          "application/json");
    }));
  ASSERT_TRUE(playUntil([&] {
    return std::ranges::all_of(calls, [](auto &call) {
      return call.wait_for(0s) == std::future_status::ready;
    });
  }));
  EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
  for (int i = 0; i < 10; ++i) {
    const auto answer = calls[i].get();
    ASSERT_EQ(answer.status, 200) << answer.body;
    EXPECT_EQ(jsonAt(answer.body, "answer"),
              std::format("s{}: you said hi {}", i, i));
  }

  // A trigger stepped every frame while the run waits has not run each time.
  auto &runs = PhEngine::getInstance().getSubsystem<PhGraphRunServer>();
  ASSERT_TRUE(playUntil([&] { return runs.getRuns("Chat").front().isOver(); }));
  const auto steps = runs.getSteps(runs.getRuns("Chat").front().id);
  const auto trigger = std::ranges::find(steps, std::string("Chat Trigger"),
                                         &PhGraphRunStep::nodeName);
  ASSERT_NE(trigger, steps.end());
  // The message, its error cleared, the answer arriving, the reply: of some
  // sixty frames.
  EXPECT_LE(trigger->runs, 4);

  // The page itself, and a message that is not one.
  const auto html = meanwhile([this] { return client().get("/page"); });
  EXPECT_EQ(html.status, 200);
  EXPECT_NE(html.body.find("Ask the docs"), std::string::npos);
  const auto empty = meanwhile([this] {
    return client().post("/page", R"({"session":"x"})", "application/json");
  });
  EXPECT_EQ(empty.status, 400);
}

// The editor's Chat panel and an assistant say it without the page.
TEST_F(PhWebPageTest, AskedWithoutThePage) {
  auto *chat = echoChat(scene, page);
  const std::string early = chat->ask("hello", "x");
  EXPECT_EQ(phValueText(*phValueAt(chat->answerOf(early), "state")), "failed");
  EXPECT_NE(phValueText(*phValueAt(chat->answerOf(early), "error"))
                .find("Not playing"),
            std::string::npos);

  play();
  const std::string id = chat->ask("hello", "x");
  ASSERT_TRUE(playUntil([&] {
    return phValueText(*phValueAt(chat->answerOf(id), "state")) != "waiting";
  }));
  const PhVariant answer = chat->answerOf(id);
  EXPECT_EQ(phValueText(*phValueAt(answer, "state")), "answered");
  EXPECT_EQ(phValueText(*phValueAt(answer, "answer")), "x: you said hello");
}

TEST_F(PhWebPageTest, APasswordKeepsOthersOut) {
  PhSettingsServer::section<PhCredentialSettings>()->secrets["page"] = "pw";
  page->setUser("me");
  page->setCredential("page");
  echoChat(scene, page);
  play();
  const auto refused = meanwhile([this] { return client().get("/page"); });
  EXPECT_EQ(refused.status, 401);
  const auto let = meanwhile([this] {
    return client().post("/page", R"({"message":"hi","session":"a"})",
                         "application/json",
                         {{"Authorization", "Basic bWU6cHc="}}); // me:pw
  });
  EXPECT_EQ(let.status, 200) << let.body;
  PhSettingsServer::section<PhCredentialSettings>()->secrets.erase("page");
}

// Without a password only this machine may reach it.
TEST_F(PhWebPageTest, OpenToOthersOnlyWithAPassword) {
  page->setAddress("0.0.0.0");
  page->enable();
  ASSERT_TRUE(playUntil([&] {
    return page->getStatus().message.find("no password") != std::string::npos;
  })) << page->getStatus().message;
}

// ------------------------------------------------------------------- Form

namespace {

PhFormTriggerNode *thanksForm(PhGraphScene &scene,
                              std::shared_ptr<PhWebPageResource> page) {
  scene.setName("Form");
  auto *form = add<PhFormTriggerNode>(scene);
  form->setPage(page);
  form->setTitle("Sign up");
  form->setFields({"name*: Your name", "age (number)",
                   "plan = [\"Free\", \"Pro\"]", "photo (file)"});
  auto *wait = add<PhDelayNode>(scene);
  wait->setDelaySeconds(0.05);
  auto *format = add<PhFormatTextNode>(scene);
  format->setFormat("Thanks {{name}} ({{age}}, {{plan}}) {{files}}");
  wire(scene, form, "submitted", wait, "in");
  wire(scene, wait, "out", form, "reply");
  wire(scene, form, "name", format, "name");
  wire(scene, form, "age", format, "age");
  wire(scene, form, "plan", format, "plan");
  wire(scene, form, "files", format, "files");
  wire(scene, format, "text", form, "response");
  return form;
}

} // namespace

TEST_F(PhWebPageTest, AFormIsAPageAndEachSendingARun) {
  auto *form = thanksForm(scene, page);
  for (const char *pin : {"name", "age", "plan", "photo"})
    EXPECT_NE(form->findOutput(pin), nullptr) << pin;
  play();

  const auto html = meanwhile([this] { return client().get("/page"); });
  EXPECT_NE(html.body.find("Sign up"), std::string::npos);
  EXPECT_NE(html.body.find("Your name"), std::string::npos);
  EXPECT_NE(html.body.find("multipart/form-data"), std::string::npos);

  const auto sent = meanwhile([this] {
    return client().post("/page", "name=Ada&age=36&plan=Pro",
                         "application/x-www-form-urlencoded");
  });
  EXPECT_EQ(sent.status, 200);
  EXPECT_NE(sent.body.find("Thanks Ada (36, Pro)"), std::string::npos)
      << sent.body;

  const auto missing = meanwhile([this] {
    return client().post("/page", R"({"age":"3"})", "application/json");
  });
  EXPECT_EQ(missing.status, 400);
  EXPECT_NE(missing.body.find("Your name"), std::string::npos) << missing.body;
}

// A file sent is kept for the run, where the workflow finds it by its path.
TEST_F(PhWebPageTest, AFileSentIsKept) {
  thanksForm(scene, page);
  play();
  const std::string boundary = "XyZ";
  std::string body;
  const auto part = [&](const std::string &headers, const std::string &value) {
    body += "--" + boundary + "\r\n" + headers + "\r\n\r\n" + value + "\r\n";
  };
  part("Content-Disposition: form-data; name=\"name\"", "Bo");
  part("Content-Disposition: form-data; name=\"photo\"; "
       "filename=\"../me.png\"\r\nContent-Type: image/png",
       std::string("\x89PNG\0data", 9));
  body += "--" + boundary + "--\r\n";
  const auto sent = meanwhile([&] {
    return client().post("/page", body,
                         "multipart/form-data; boundary=" + boundary);
  });
  ASSERT_EQ(sent.status, 200) << sent.body;

  const auto start = sent.body.find("[{");
  ASSERT_NE(start, std::string::npos) << sent.body;
  // The page writes the JSON's quotes as entities.
  std::string files = sent.body.substr(start, sent.body.find("}]") + 2 - start);
  for (size_t at; (at = files.find("&quot;")) != std::string::npos;)
    files.replace(at, 6, "\"");
  EXPECT_EQ(jsonAt(files, "[0].name"), "../me.png");
  EXPECT_EQ(jsonAt(files, "[0].size"), "9");
  const std::string path = jsonAt(files, "[0].path");
  EXPECT_TRUE(path.ends_with("/me.png")) << path;
  std::ifstream kept(PhFilePath::resolve(path), std::ios::binary);
  std::stringstream content;
  content << kept.rdbuf();
  EXPECT_EQ(content.str(), std::string("\x89PNG\0data", 9));
}
