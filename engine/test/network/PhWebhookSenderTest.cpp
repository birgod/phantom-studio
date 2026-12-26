#include "graph/PhGraphPort.hpp"
#include "graph/nodes/network/PhWebhookReceiveNode.hpp"
#include "graph/nodes/network/PhWebhookSendNode.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "resource/network/PhWebhookReceiverResource.hpp"
#include "resource/network/PhWebhookSenderResource.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"

#include <chrono>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

template <typename Condition> bool eventually(Condition condition) {
  for (int i = 0; i < 500; ++i) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

PhWebhookOutcome outcomeOf(std::future<PhWebhookOutcome> &future) {
  if (future.wait_for(10s) != std::future_status::ready)
    return {.error = "no outcome in the test's time"};
  return future.get();
}

// "whsec_" + Base64 of "0123456789abcdef".
constexpr const char *kStandardSecret = "whsec_MDEyMzQ1Njc4OWFiY2RlZg==";

// The other end: answers each call with the next of `answers` (the last one
// again once they run out), and keeps what came.
struct FakeEnd {
  struct Answer {
    int status = 200;
    std::string retryAfter;
  };

  PhHttpServer server;
  std::mutex mutex;
  std::deque<Answer> answers;
  std::vector<PhHttpServer::Request> calls;

  explicit FakeEnd(std::vector<Answer> scripted = {{200, {}}})
      : answers(scripted.begin(), scripted.end()) {
    server.post("/hook", [this](const PhHttpServer::Request &request,
                                PhHttpServer::Reply &reply) {
      std::lock_guard lock(mutex);
      calls.push_back(request);
      const Answer answer = answers.front();
      if (answers.size() > 1)
        answers.pop_front();
      reply.set(answer.status, R"({"seen":true})", "application/json");
      if (!answer.retryAfter.empty())
        reply.headers.emplace_back("Retry-After", answer.retryAfter);
    });
    EXPECT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  }
  ~FakeEnd() { server.stop(); }

  std::string url() const {
    return "http://127.0.0.1:" + std::to_string(server.port()) + "/hook";
  }
  std::vector<PhHttpServer::Request> seen() {
    std::lock_guard lock(mutex);
    return calls;
  }
};

struct SenderFixture : ::testing::Test {
  PhSettingsServer settings;
  std::shared_ptr<PhWebhookSenderResource> hook =
      std::make_shared<PhWebhookSenderResource>();

  void SetUp() override {
    settings.initialize();
    auto *credentials = PhSettingsServer::section<PhCredentialSettings>();
    credentials->secrets["out"] = kStandardSecret;
    credentials->secrets["token"] = "s3cret";
    hook->setCredential("out");
    hook->setRetryDelay(0.01);
  }
  void TearDown() override {
    while (hook->isEnabled())
      hook->disable();
    hook.reset();
    settings.finalize();
  }
};

} // namespace

TEST_F(SenderFixture, AReceiverTakesWhatItSignsWithStandardWebhooks) {
  PhWebhookReceiverResource receiver;
  receiver.setAddress("127.0.0.1");
  receiver.setPort(freeTcpPort());
  receiver.setScheme(PhWebhookScheme::StandardWebhooks);
  receiver.setCredential("out");
  auto listener = receiver.listen({});
  receiver.enable();
  ASSERT_TRUE(eventually([&] {
    return receiver.status().message.starts_with("Listening at");
  })) << receiver.status().message;

  hook->setUrl(receiver.url());
  hook->enable();
  auto future = hook->submit(R"({"zone":"A"})");
  const PhWebhookOutcome outcome = outcomeOf(future);
  EXPECT_TRUE(outcome.ok) << outcome.error;
  EXPECT_EQ(outcome.status, 200);
  EXPECT_EQ(outcome.attempts, 1);

  const auto taken = listener->take();
  ASSERT_EQ(taken.size(), 1u);
  EXPECT_EQ(taken[0].delivery.body, R"({"zone":"A"})");
  EXPECT_TRUE(taken[0].delivery.id.starts_with("msg_"));
  receiver.disable();
}

TEST_F(SenderFixture, WhatTheOtherEndDidNotTakeIsSentAgainAsItself) {
  FakeEnd end({{503, {}}, {503, {}}, {200, {}}});
  hook->setUrl(end.url());
  hook->enable();
  auto future = hook->submit("{}");
  const PhWebhookOutcome outcome = outcomeOf(future);
  EXPECT_TRUE(outcome.ok) << outcome.error;
  EXPECT_EQ(outcome.attempts, 3);

  const auto calls = end.seen();
  ASSERT_EQ(calls.size(), 3u);
  // A receiver knows a resend by its id.
  EXPECT_FALSE(calls[0].header("webhook-id").empty());
  EXPECT_EQ(calls[1].header("webhook-id"), calls[0].header("webhook-id"));
  EXPECT_EQ(calls[2].header("webhook-id"), calls[0].header("webhook-id"));
}

TEST_F(SenderFixture, RetryAfterIsWaitedFor) {
  FakeEnd end({{429, "1"}, {200, {}}});
  hook->setUrl(end.url());
  hook->enable();
  const auto start = std::chrono::steady_clock::now();
  auto future = hook->submit("{}");
  const PhWebhookOutcome outcome = outcomeOf(future);
  EXPECT_TRUE(outcome.ok) << outcome.error;
  EXPECT_EQ(outcome.attempts, 2);
  EXPECT_GE(std::chrono::steady_clock::now() - start, 900ms);
}

TEST_F(SenderFixture, ARefusalIsNotSentAgainAndNamesTheSecret) {
  FakeEnd end({{401, {}}});
  hook->setUrl(end.url());
  hook->enable();
  auto future = hook->submit("{}");
  const PhWebhookOutcome outcome = outcomeOf(future);
  EXPECT_FALSE(outcome.ok);
  EXPECT_EQ(outcome.status, 401);
  EXPECT_EQ(outcome.attempts, 1);
  EXPECT_NE(outcome.error.find("'out'"), std::string::npos) << outcome.error;
  EXPECT_EQ(hook->status().severity, PhSeverity::Error);
  EXPECT_EQ(end.seen().size(), 1u);
}

TEST_F(SenderFixture, GivesUpAfterItsRetries) {
  FakeEnd end({{500, {}}});
  hook->setUrl(end.url());
  hook->setRetries(2);
  hook->enable();
  auto future = hook->submit("{}");
  const PhWebhookOutcome outcome = outcomeOf(future);
  EXPECT_FALSE(outcome.ok);
  EXPECT_EQ(outcome.status, 500);
  EXPECT_EQ(outcome.attempts, 3);
}

TEST_F(SenderFixture, WhatIsSentArrivesInOrderWhileTheOtherEndIsAway) {
  FakeEnd end({{503, {}}, {503, {}}, {503, {}}, {200, {}}});
  hook->setUrl(end.url());
  hook->enable();
  std::vector<std::future<PhWebhookOutcome>> futures;
  for (const char *body : {"1", "2", "3"})
    futures.push_back(hook->submit(body));
  for (auto &future : futures) {
    const PhWebhookOutcome outcome = outcomeOf(future);
    EXPECT_TRUE(outcome.ok) << outcome.error;
  }
  std::vector<std::string> taken;
  for (const auto &call : end.seen())
    if (taken.empty() || taken.back() != call.body)
      taken.push_back(call.body);
  EXPECT_EQ(taken, (std::vector<std::string>{"1", "2", "3"}));
}

TEST_F(SenderFixture, PastItsQueueLimitTheOldestAreDropped) {
  // Nothing listens there: each try fails, and the next is a while away.
  hook->setUrl("http://127.0.0.1:" + std::to_string(freeTcpPort()) + "/hook");
  hook->setRetryDelay(30.0);
  hook->setQueueLimit(2);
  hook->enable();
  std::vector<std::future<PhWebhookOutcome>> futures;
  for (const char *body : {"1", "2", "3", "4"})
    futures.push_back(hook->submit(body));
  int dropped = 0;
  for (auto &future : futures)
    if (future.wait_for(0s) == std::future_status::ready &&
        future.get().error.starts_with("Dropped"))
      ++dropped;
  EXPECT_EQ(dropped, 2);

  // What still waits is told once nothing uses it.
  hook->disable();
  ASSERT_EQ(futures.back().wait_for(1s), std::future_status::ready);
  EXPECT_NE(futures.back().get().error.find("no longer in use"),
            std::string::npos);
}

TEST_F(SenderFixture, NotInUseItFailsAtOnce) {
  hook->setUrl("http://127.0.0.1:1/hook");
  auto future = hook->submit("{}");
  ASSERT_EQ(future.wait_for(0s), std::future_status::ready);
  EXPECT_NE(future.get().error.find("not in use"), std::string::npos);
}

TEST_F(SenderFixture, AMissingSecretFailsWhatIsSentByItsName) {
  FakeEnd end;
  hook->setUrl(end.url());
  hook->setCredential("nowhere");
  hook->enable();
  auto future = hook->submit("{}");
  const PhWebhookOutcome outcome = outcomeOf(future);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.find("'nowhere'"), std::string::npos)
      << outcome.error;
  EXPECT_TRUE(end.seen().empty());
}

TEST_F(SenderFixture, AUrlThatIsASecretIsNeverShown) {
  FakeEnd end;
  // The path is the secret, as Slack's and Discord's are.
  PhSettingsServer::section<PhCredentialSettings>()->secrets["slack"] =
      end.url() + "?key=T000B000XXXX";
  hook->setScheme(PhWebhookScheme::None);
  hook->setUrlSecret("slack");
  hook->setFormat(PhWebhookFormat::Slack);
  const std::string result = hook->sendText("Someone came in");
  EXPECT_NE(result.find(R"("ok":true)"), std::string::npos) << result;
  ASSERT_EQ(end.seen().size(), 1u);
  EXPECT_EQ(end.seen()[0].body, R"({"text":"Someone came in"})");

  hook->enable();
  ASSERT_TRUE(
      eventually([&] { return hook->status().severity == PhSeverity::Ok; }));
  EXPECT_EQ(hook->status().message.find("XXXX"), std::string::npos);
  EXPECT_NE(hook->status().message.find("127.0.0.1"), std::string::npos);
}

TEST_F(SenderFixture, DiscordTakesItsTextAsContent) {
  hook->setFormat(PhWebhookFormat::Discord);
  EXPECT_EQ(hook->bodyOf("a \"quote\""), R"({"content":"a \"quote\""})");
  hook->setFormat(PhWebhookFormat::Json);
  EXPECT_EQ(hook->bodyOf("hi"), R"({"text":"hi"})");
}

TEST_F(SenderFixture, ATokenGoesInItsHeader) {
  FakeEnd end;
  hook->setUrl(end.url());
  hook->setScheme(PhWebhookScheme::Token);
  hook->setCredential("token");
  hook->setHeaders({{"X-Source", "phantom"}});
  const std::string result = hook->send("{}");
  EXPECT_NE(result.find(R"("ok":true)"), std::string::npos) << result;
  ASSERT_EQ(end.seen().size(), 1u);
  EXPECT_EQ(end.seen()[0].header("Authorization"), "Bearer s3cret");
  EXPECT_EQ(end.seen()[0].header("X-Source"), "phantom");
}

TEST_F(SenderFixture, TheNodeSendsWithoutWaiting) {
  FakeEnd end({{503, {}}, {200, {}}});
  hook->setUrl(end.url());
  hook->enable();
  PhWebhookSendNode node;
  node.setWebhook(hook);
  node.startNode();
  node.findInput("text")->setValue(PhVariant(std::string("hello")));
  node.findInput("trigger")->receivePulse();
  node.process();
  EXPECT_EQ(node.findOutput("waiting")->value().toInteger(), 1);
  ASSERT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("waiting")->value().toInteger() == 0;
  }));
  EXPECT_EQ(node.findOutput("status")->value().toInteger(), 200);
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  EXPECT_EQ(end.seen().back().body, R"({"text":"hello"})");
  node.stopNode();
}

// Started again, a scene sends nothing for a trigger it had before.
TEST_F(SenderFixture, ARestartedGraphDoesNotSendAgain) {
  FakeEnd end;
  hook->setUrl(end.url());
  hook->enable();
  PhGraphScene scene;
  auto *button = scene.graph().createNode("ManualTriggerNode");
  auto *send = scene.graph().createNode("WebhookSendNode");
  ASSERT_TRUE(button && send);
  static_cast<PhWebhookSendNode *>(send)->setWebhook(hook);
  send->findInput("text")->setValue(PhVariant(std::string("hello")));
  ASSERT_TRUE(
      scene.graph().connectByPortNames(button, "fired", send, "trigger"));
  const auto sent = [&](size_t count) {
    return eventually([&] {
      scene.update(0.016);
      return end.seen().size() >= count &&
             send->findOutput("waiting")->value().toInteger() == 0;
    });
  };
  scene.start();
  scene.update(0.016);
  scene.graph().processNode(button);
  ASSERT_TRUE(sent(1));

  scene.stop();
  scene.start();
  for (int i = 0; i < 5; ++i)
    scene.update(0.016);
  EXPECT_EQ(send->findOutput("waiting")->value().toInteger(), 0);
  // The next one it does send.
  scene.graph().processNode(button);
  ASSERT_TRUE(sent(2));
  EXPECT_EQ(end.seen().size(), 2u);
  scene.stop();
}

// A busy node's pulse waits a frame, and a later one took its place: of three
// calls relayed a frame apart, the middle one was lost.
TEST_F(SenderFixture, ARelayInAGraphPassesOnEveryCallInOrder) {
  FakeEnd end;
  hook->setUrl(end.url());
  hook->setScheme(PhWebhookScheme::None);
  hook->enable();
  auto receiver = std::make_shared<PhWebhookReceiverResource>();
  receiver->setAddress("127.0.0.1");
  receiver->setPort(freeTcpPort());
  receiver->setScheme(PhWebhookScheme::None);
  receiver->enable();
  ASSERT_TRUE(eventually(
      [&] { return receiver->status().message.starts_with("Listening at"); }));

  PhGraphScene scene;
  auto *receive = static_cast<PhWebhookReceiveNode *>(
      scene.graph().createNode("WebhookReceiveNode"));
  auto *send = static_cast<PhWebhookSendNode *>(
      scene.graph().createNode("WebhookSendNode"));
  receive->setWebhook(receiver);
  send->setWebhook(hook);
  ASSERT_TRUE(
      scene.graph().connectByPortNames(receive, "received", send, "trigger"));
  ASSERT_TRUE(scene.graph().connectByPortNames(receive, "body", send, "body"));
  scene.start();

  const auto [base, path] = phSplitUrl(receiver->url());
  PhHttpClient client(base);
  std::vector<std::string> sent;
  for (int i = 1; i <= 20; ++i) {
    sent.push_back(std::to_string(i));
    ASSERT_EQ(client.post(path, sent.back(), "application/json").status, 200);
    // Some arrive between frames, some together.
    if (i % 3 == 0)
      scene.update(0.016);
  }
  ASSERT_TRUE(eventually([&] {
    scene.update(0.016);
    return end.seen().size() >= sent.size() &&
           send->findOutput("waiting")->value().toInteger() == 0;
  })) << end.seen().size();
  std::vector<std::string> bodies;
  for (const auto &call : end.seen())
    bodies.push_back(call.body);
  EXPECT_EQ(bodies, sent);
  scene.stop();
  receiver->disable();
}
