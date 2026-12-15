#include "PhEngine.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhWebhook.hpp"
#include "resource/network/PhWebhookReceiverResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/network/PhWebhookReceiveNode.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhEngineConfig.hpp"

#include <chrono>
#include <future>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

template <typename Condition> bool eventually(Condition condition) {
  for (int i = 0; i < 300; ++i) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

int64_t nowSeconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

PhHttpClient::Headers
headersOf(const std::vector<std::pair<std::string, std::string>> &signature) {
  return PhHttpClient::Headers(signature.begin(), signature.end());
}

struct ReceiverFixture : ::testing::Test {
  PhSettingsServer settings;
  std::shared_ptr<PhWebhookReceiverResource> hook =
      std::make_shared<PhWebhookReceiverResource>();
  uint16_t port = freeTcpPort();

  void SetUp() override {
    settings.initialize();
    PhSettingsServer::section<PhCredentialSettings>()->secrets["hook"] =
        "s3cret";
    hook->setAddress("127.0.0.1");
    hook->setPort(port);
    hook->setPath("/hooks/test");
    hook->setScheme(PhWebhookScheme::Token);
    hook->setCredential("hook");
  }
  void TearDown() override {
    hook->disable();
    settings.finalize();
  }

  // Enabled, as a scene's claim does, and serving.
  void serve() {
    hook->enable();
    ASSERT_TRUE(eventually([&] {
      return hook->getStatus().message.starts_with("Listening at");
    })) << hook->getStatus().message;
  }

  PhHttpClient client() const {
    PhHttpClient c("http://127.0.0.1:" + std::to_string(port));
    c.setReadTimeout(5);
    return c;
  }

  PhHttpClient::Response post(const std::string &body,
                              PhHttpClient::Headers headers = {
                                  {"Authorization", "Bearer s3cret"}}) const {
    return client().post("/hooks/test", body, "application/json", headers);
  }
};

} // namespace

TEST_F(ReceiverFixture, ServesOnlyWhileInUse) {
  EXPECT_EQ(post("{}").status, 0); // nothing listens yet
  auto listener = hook->listen({});
  serve();
  EXPECT_EQ(hook->url(),
            "http://127.0.0.1:" + std::to_string(port) + "/hooks/test");
  const auto answer = post(R"({"zone":"A"})");
  EXPECT_EQ(answer.status, 200);
  EXPECT_EQ(answer.body, R"({"ok":true})");
  const auto taken = listener->take();
  ASSERT_EQ(taken.size(), 1u);
  EXPECT_EQ(taken[0].delivery.body, R"({"zone":"A"})");
  EXPECT_EQ(taken[0].delivery.from, "127.0.0.1");
  EXPECT_FALSE(taken[0].reply);

  hook->disable();
  PhTcpListener free;
  EXPECT_TRUE(eventually(
      [&] { return free.listen(PhEndpoint(PhIpAddress::loopback(), port)); }));
}

TEST_F(ReceiverFixture, AWrongTokenIsRefusedAndSaidSo) {
  auto listener = hook->listen({});
  serve();
  EXPECT_EQ(post("{}", {{"Authorization", "Bearer guess"}}).status, 401);
  EXPECT_TRUE(listener->take().empty());
  const auto status = hook->getStatus();
  EXPECT_EQ(status.severity, PhSeverity::Warning);
  EXPECT_NE(status.message.find("1 refused: the token does not match"),
            std::string::npos)
      << status.message;
  EXPECT_EQ(status.message.find("s3cret"), std::string::npos);
  EXPECT_NE(hook->recent().find(R"("refused":"the token does not match")"),
            std::string::npos)
      << hook->recent();
}

TEST_F(ReceiverFixture, AMissingSecretIsSaidByItsName) {
  hook->setCredential("nobody-has-this");
  hook->enable();
  EXPECT_TRUE(eventually([&] {
    return hook->getStatus().message.find("nobody-has-this") !=
           std::string::npos;
  })) << hook->getStatus().message;
}

TEST_F(ReceiverFixture, CheckingNothingIsServedOnlyToThisMachine) {
  hook->setScheme(PhWebhookScheme::None);
  hook->setAddress("0.0.0.0");
  hook->enable();
  EXPECT_TRUE(eventually([&] {
    return hook->getStatus().message.find("checks nothing") !=
           std::string::npos;
  })) << hook->getStatus().message;
  hook->setAddress("127.0.0.1");
  EXPECT_TRUE(eventually([&] {
    return hook->getStatus().message.starts_with("Listening at");
  })) << hook->getStatus().message;
  EXPECT_EQ(post("{}", {}).status, 200);
}

TEST_F(ReceiverFixture, GitHubsPingIsAnsweredAndAResendDropped) {
  hook->setScheme(PhWebhookScheme::GitHub);
  auto listener = hook->listen({});
  serve();
  PhWebhookAuth auth;
  auth.scheme = PhWebhookScheme::GitHub;
  auth.secret = "s3cret";
  const auto send = [&](const std::string &event, const std::string &id) {
    const std::string body = R"({"ref":"refs/heads/main"})";
    auto headers = headersOf(phWebhookSignatureHeaders(auth, body, "", 0));
    headers.emplace_back("X-GitHub-Event", event);
    headers.emplace_back("X-GitHub-Delivery", id);
    return client().post("/hooks/test", body, "application/json", headers);
  };
  EXPECT_EQ(send("ping", "d-0").status, 200);
  EXPECT_TRUE(listener->take().empty());

  EXPECT_EQ(send("push", "d-1").body, R"({"ok":true})");
  EXPECT_EQ(send("push", "d-1").body, R"({"ok":true,"duplicate":true})");
  const auto taken = listener->take();
  ASSERT_EQ(taken.size(), 1u);
  EXPECT_EQ(taken[0].delivery.event, "push");
  EXPECT_EQ(taken[0].delivery.id, "d-1");
}

TEST_F(ReceiverFixture, SlacksChallengeIsSentBack) {
  hook->setScheme(PhWebhookScheme::Slack);
  auto listener = hook->listen({});
  serve();
  PhWebhookAuth auth;
  auth.scheme = PhWebhookScheme::Slack;
  auth.secret = "s3cret";
  const std::string body =
      R"({"type":"url_verification","challenge":"3eZbrw1aBm2rZgRNFdxV2595E9CY3gmdALWMmHkvFXO7tYXAYM8P"})";
  const auto answer = client().post(
      "/hooks/test", body, "application/json",
      headersOf(phWebhookSignatureHeaders(auth, body, "", nowSeconds())));
  EXPECT_EQ(answer.status, 200);
  EXPECT_EQ(answer.body,
            "3eZbrw1aBm2rZgRNFdxV2595E9CY3gmdALWMmHkvFXO7tYXAYM8P");
  EXPECT_TRUE(listener->take().empty());
}

TEST_F(ReceiverFixture, AListenerTakesOnlyTheEventsItNames) {
  hook->setEventHeader("X-Event");
  auto pushes = hook->listen({"push"});
  auto all = hook->listen({});
  serve();
  post("{}", {{"Authorization", "Bearer s3cret"}, {"X-Event", "push"}});
  post("{}", {{"Authorization", "Bearer s3cret"}, {"X-Event", "issue"}});
  EXPECT_EQ(pushes->take().size(), 1u);
  EXPECT_EQ(all->take().size(), 2u);
}

// --- The node ----------------------------------------------------------------

TEST_F(ReceiverFixture, TheNodeFiresOncePerCallAFrame) {
  serve();
  PhWebhookReceiveNode node;
  node.setWebhook(hook);
  node.sceneStart();
  for (const char *zone : {"A", "B", "C"})
    post(std::string(R"({"zone":")") + zone + R"("})");
  std::vector<std::string> data;
  uint64_t seen = node.findOutput("received")->revision();
  for (int frame = 0; frame < 5; ++frame) {
    node.process();
    if (const uint64_t r = node.findOutput("received")->revision(); r != seen) {
      seen = r;
      data.push_back(phValueText(node.findOutput("data")->value()));
    }
  }
  EXPECT_EQ(data,
            (std::vector<std::string>{R"({"zone":"A"})", R"({"zone":"B"})",
                                      R"({"zone":"C"})"}));
  node.sceneStop();
}

TEST_F(ReceiverFixture, AFormComesOutAsJson) {
  serve();
  PhWebhookReceiveNode node;
  node.setWebhook(hook);
  node.sceneStart();
  client().post("/hooks/test", "command=%2Fshow&text=hello+world&n=3",
                "application/x-www-form-urlencoded",
                {{"Authorization", "Bearer s3cret"}});
  ASSERT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("data")->value().isValid();
  }));
  EXPECT_EQ(phValueText(node.findOutput("data")->value()),
            R"({"command":"/show","n":"3","text":"hello world"})");
  node.sceneStop();
}

TEST_F(ReceiverFixture, FromGraphTheCallerGetsTheGraphsReply) {
  hook->setReply(PhWebhookReply::FromGraph);
  serve();
  PhWebhookReceiveNode node;
  node.setWebhook(hook);
  node.sceneStart();
  auto call = std::async(std::launch::async, [&] { return post("{}"); });
  const uint64_t before = node.findOutput("received")->revision();
  ASSERT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("received")->revision() != before;
  }));
  node.findInput("status")->setValue(PhVariant(201));
  node.findInput("response")->setValue(PhVariant(std::string(R"({"x":1})")));
  node.findInput("reply")->receivePulse();
  node.process();
  const auto answer = call.get();
  EXPECT_EQ(answer.status, 201);
  EXPECT_EQ(answer.body, R"({"x":1})");
  node.sceneStop();
}

TEST_F(ReceiverFixture, FromGraphACallerNotAnsweredInTimeGets504) {
  hook->setReply(PhWebhookReply::FromGraph);
  hook->setReplyTimeout(0.3);
  serve();
  PhWebhookReceiveNode node;
  node.setWebhook(hook);
  node.sceneStart();
  const auto answer = post("{}");
  EXPECT_EQ(answer.status, 504);
  node.sceneStop();
}

TEST_F(ReceiverFixture, FromGraphNobodyListeningIsAnsweredAtOnce) {
  hook->setReply(PhWebhookReply::FromGraph);
  serve();
  const auto before = std::chrono::steady_clock::now();
  EXPECT_EQ(post("{}").status, 200);
  EXPECT_LT(std::chrono::steady_clock::now() - before, 2s);
}

TEST_F(ReceiverFixture, StoppingLetsAWaitingCallerGo) {
  hook->setReply(PhWebhookReply::FromGraph);
  hook->setReplyTimeout(30);
  auto listener = hook->listen({});
  serve();
  auto call = std::async(std::launch::async, [&] { return post("{}"); });
  ASSERT_TRUE(eventually(
      [&] { return !hook->recent().empty() && hook->recent() != "[]"; }));
  const auto before = std::chrono::steady_clock::now();
  hook->disable();
  EXPECT_LT(std::chrono::steady_clock::now() - before, 5s);
  EXPECT_EQ(call.get().status, 503);
}

// Scripts and the MCP tools hear a call on the main thread, as the engine
// steps.
TEST(PhWebhookReceiverSignal, ACallIsToldOnTheMainThread) {
  PhEngineConfig config;
  config.gpu = PhEngineGpu::Off;
  config.display = PhEngineDisplay::Off;
  config.secrets["hook"] = "s3cret";
  auto &engine = PhEngine::getInstance();
  ASSERT_TRUE(engine.initialize(config));
  {
    const uint16_t port = freeTcpPort();
    auto hook = std::make_shared<PhWebhookReceiverResource>();
    hook->setAddress("127.0.0.1");
    hook->setPort(port);
    hook->setScheme(PhWebhookScheme::Token);
    hook->setCredential("hook");
    std::vector<std::string> heard;
    const auto mainThread = std::this_thread::get_id();
    bool onMain = false;
    hook->received().connect([&](const PhWebhookDelivery &delivery) {
      heard.push_back(delivery.body);
      onMain = std::this_thread::get_id() == mainThread;
    });
    hook->enable();
    ASSERT_TRUE(eventually([&] {
      return hook->getStatus().message.starts_with("Listening at");
    })) << hook->getStatus().message;
    PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
    client.setReadTimeout(5);
    EXPECT_EQ(client
                  .post("/webhook", R"({"n":1})", "application/json",
                        {{"Authorization", "Bearer s3cret"}})
                  .status,
              200);
    EXPECT_TRUE(eventually([&] {
      engine.update();
      return !heard.empty();
    }));
    EXPECT_EQ(heard, (std::vector<std::string>{R"({"n":1})"}));
    EXPECT_TRUE(onMain);
    hook->disable();
  }
  engine.finalize();
}
