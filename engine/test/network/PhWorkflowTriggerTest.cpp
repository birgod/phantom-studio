#include "PhEngine.hpp"
#include "core/PhCron.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhImage.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhMimeMessage.hpp"
#include "network/PhTcpListener.hpp"
#include "resource/network/PhMailboxResource.hpp"
#include "resource/network/PhWebhookReceiverResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/flow/PhFailNode.hpp"
#include "scene/graph/nodes/flow/PhForEachNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/nodes/network/PhMailReceiveNode.hpp"
#include "scene/graph/nodes/network/PhWebhookReceiveNode.hpp"
#include "scene/graph/nodes/text/PhFormatTextNode.hpp"
#include "scene/graph/nodes/time/PhDelayNode.hpp"
#include "scene/graph/nodes/time/PhScheduleNode.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhFakeImapServer.hpp"
#include "PhTestCertificates.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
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

template <typename T> T *add(PhGraphScene &scene) {
  return static_cast<T *>(scene.addNode(std::make_shared<T>()));
}

void wire(PhGraphScene &scene, PhGraphNode *from, const char *output,
          PhGraphNode *to, const char *input) {
  ASSERT_NE(scene.connectByPortNames(from, output, to, input), nullptr)
      << from->getName() << "." << output << " -> " << to->getName() << "."
      << input;
}

// Local time as a clock on the wall says it, in Unix seconds.
int64_t local(int year, int month, int day, int hour, int minute,
              int second = 0) {
  std::tm tm{};
  tm.tm_year = year - 1900;
  tm.tm_mon = month - 1;
  tm.tm_mday = day;
  tm.tm_hour = hour;
  tm.tm_min = minute;
  tm.tm_sec = second;
  tm.tm_isdst = -1;
  return static_cast<int64_t>(std::mktime(&tm));
}

// The engine, for its run server; a graph played as the engine's loop would.
class PhWorkflowTriggerTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }
  void TearDown() override { runs().clear(); }

  static PhGraphRunServer &runs() {
    return PhEngine::getInstance().getSubsystem<PhGraphRunServer>();
  }

  static bool playUntil(PhGraphScene &scene, const std::function<bool()> &done,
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

  static size_t over(const std::string &graph) {
    size_t count = 0;
    for (const auto &run : runs().getRuns(graph))
      count += run.isOver() ? 1 : 0;
    return count;
  }
};

class PhWebhookWorkflowTest : public PhWorkflowTriggerTest {
protected:
  std::shared_ptr<PhWebhookReceiverResource> hook =
      std::make_shared<PhWebhookReceiverResource>();
  uint16_t port = freeTcpPort();

  void SetUp() override {
    hook->setAddress("127.0.0.1");
    hook->setPort(port);
    hook->setPath("/hooks/order");
    hook->setScheme(PhWebhookScheme::None);
    hook->setReply(PhWebhookReply::FromGraph);
  }
  void TearDown() override {
    while (hook->isEnabled())
      hook->disable();
    PhWorkflowTriggerTest::TearDown();
  }

  PhHttpClient::Response post(const std::string &body) const {
    PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
    client.setReadTimeout(20);
    return client.post("/hooks/order", body, "application/json");
  }

  // A workflow that answers each call with its own body after `delay`.
  PhWebhookReceiveNode *echo(PhGraphScene &scene, double delay) {
    scene.setName("Echo");
    scene.setExecution(PhGraphExecution::PerEvent);
    auto *receive = add<PhWebhookReceiveNode>(scene);
    receive->setWebhook(hook);
    auto *wait = add<PhDelayNode>(scene);
    wait->setDelaySeconds(delay);
    auto *format = add<PhFormatTextNode>(scene);
    format->setFormat("got {{body}}");
    wire(scene, receive, "received", wait, "in");
    wire(scene, wait, "out", receive, "reply");
    wire(scene, receive, "body", format, "body");
    wire(scene, format, "text", receive, "response");
    return receive;
  }

  void serve() {
    hook->enable();
    ASSERT_TRUE(playUntil(scene, [&] {
      return hook->getStatus().message.starts_with("Listening at");
    })) << hook->getStatus().message;
  }

  PhGraphScene scene;
};

} // namespace

// ------------------------------------------------------------------- Cron

TEST(PhCron, NamesTheNextMinuteOfItsFields) {
  const auto weekdays = PhCron::parse("0 9 * * 1-5");
  ASSERT_TRUE(weekdays);
  // 2026-12-16 is a Wednesday.
  EXPECT_EQ(weekdays->next(local(2026, 12, 16, 8, 59, 30)),
            local(2026, 12, 16, 9, 0));
  EXPECT_EQ(weekdays->next(local(2026, 12, 16, 9, 0)),
            local(2026, 12, 17, 9, 0));
  // Friday to Monday.
  EXPECT_EQ(weekdays->next(local(2026, 12, 18, 10, 0)),
            local(2026, 12, 21, 9, 0));

  const auto quarters = PhCron::parse("*/15 * * * *");
  ASSERT_TRUE(quarters);
  EXPECT_EQ(quarters->next(local(2026, 12, 16, 23, 50)),
            local(2026, 12, 17, 0, 0));
  EXPECT_EQ(PhCron::parse("@monthly")->next(local(2026, 12, 16, 0, 0)),
            local(2027, 1, 1, 0, 0));
  EXPECT_EQ(PhCron::parse("30 8 29 FEB *")->next(local(2026, 3, 1, 0, 0)),
            local(2028, 2, 29, 8, 30));
  // Sunday is 7 too; both day fields restricted is either.
  EXPECT_EQ(PhCron::parse("0 0 * * 7")->next(local(2026, 12, 16, 0, 0)),
            local(2026, 12, 20, 0, 0));
  EXPECT_EQ(PhCron::parse("0 0 1 * MON")->next(local(2026, 12, 16, 0, 0)),
            local(2026, 12, 21, 0, 0));
  EXPECT_EQ(PhCron::parse("0 0 30 2 *")->next(local(2026, 1, 1, 0, 0)), -1);
}

TEST(PhCron, SaysWhyItDoesNotRead) {
  std::string why;
  EXPECT_FALSE(PhCron::parse("0 9 * *", &why));
  EXPECT_NE(why.find("five fields"), std::string::npos) << why;
  EXPECT_FALSE(PhCron::parse("61 * * * *", &why));
  EXPECT_NE(why.find("minute"), std::string::npos) << why;
  EXPECT_FALSE(PhCron::parse("*/0 * * * *", &why));
  EXPECT_FALSE(PhCron::parse("0 0 * * FUNDAY", &why));
  EXPECT_NE(why.find("weekday"), std::string::npos) << why;
}

// ---------------------------------------------------------------- Webhook

// Each call is a run of its own, all at once, and each caller gets its own
// answer: the same calls one at a time would take twenty delays.
TEST_F(PhWebhookWorkflowTest, TwentyCallsAtOnceAreTwentyRunsAnsweredEach) {
  echo(scene, 0.3);
  scene.load();
  scene.start();
  serve();

  const auto start = std::chrono::steady_clock::now();
  std::vector<std::future<PhHttpClient::Response>> calls;
  for (int i = 0; i < 20; ++i)
    calls.push_back(std::async(std::launch::async, [this, i] {
      return post(std::format(R"({{"n":{}}})", i));
    }));
  std::vector<PhHttpClient::Response> answers(calls.size());
  ASSERT_TRUE(playUntil(scene, [&] {
    return std::ranges::all_of(calls, [](auto &call) {
      return call.wait_for(0s) == std::future_status::ready;
    });
  }));
  const auto took = std::chrono::steady_clock::now() - start;
  for (size_t i = 0; i < calls.size(); ++i) {
    const auto answer = calls[i].get();
    EXPECT_EQ(answer.status, 200);
    EXPECT_EQ(answer.body, std::format(R"(got {{"n":{}}})", i));
  }
  EXPECT_LT(took, 4s);
  EXPECT_TRUE(playUntil(scene, [&] { return over("Echo") == 20; }));
  // What the record shows of a run is the call.
  const auto run = runs().getRuns("Echo").front();
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_TRUE(phValueAt(run.input, "data.n").has_value());
  scene.stop();
}

// One that does not reply is answered as it ends: 500 with why when it failed.
TEST_F(PhWebhookWorkflowTest, ARunThatDoesNotReplyIsAnsweredAsItEnds) {
  scene.setName("Quiet");
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *receive = add<PhWebhookReceiveNode>(scene);
  receive->setWebhook(hook);
  auto *fail = add<PhFailNode>(scene);
  fail->setMessage("no stock for {{n}}");
  wire(scene, receive, "data", fail, "n");
  scene.load();
  scene.start();
  serve();

  auto call = std::async(std::launch::async, [this] { return post("7"); });
  ASSERT_TRUE(playUntil(
      scene, [&] { return call.wait_for(0s) == std::future_status::ready; }));
  EXPECT_EQ(call.get().status, 200); // nothing failed: nothing was wired

  wire(scene, receive, "received", fail, "in");
  call = std::async(std::launch::async, [this] { return post("7"); });
  ASSERT_TRUE(playUntil(
      scene, [&] { return call.wait_for(0s) == std::future_status::ready; }));
  const auto answer = call.get();
  EXPECT_EQ(answer.status, 500);
  EXPECT_NE(answer.body.find("no stock for 7"), std::string::npos)
      << answer.body;
  scene.stop();
}

// The open graph runs nothing itself; it keeps the last call on its outputs,
// for the editor to offer.
TEST_F(PhWebhookWorkflowTest, TheOpenGraphKeepsTheLastCallToBeLookedAt) {
  auto *receive = echo(scene, 0.0);
  scene.load();
  scene.start();
  serve();
  auto call = std::async(std::launch::async,
                         [this] { return post(R"({"zone":"A"})"); });
  ASSERT_TRUE(playUntil(
      scene, [&] { return call.wait_for(0s) == std::future_status::ready; }));
  EXPECT_EQ(call.get().body, R"(got {"zone":"A"})");
  EXPECT_EQ(phValueAt(receive->findOutput("data")->value(), "zone")
                .value_or(PhVariant())
                .toString(),
            "A");
  // Its own reply was never pulsed in the open graph.
  EXPECT_FALSE(receive->findOutput("received")->value().isValid());
  scene.stop();
}

// A trigger is where a run starts, so the graph may hold one; not in a For
// Each, where nothing starts.
TEST_F(PhWorkflowTriggerTest, ATriggerIsAllowedWhereTheRunStarts) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  add<PhWebhookReceiveNode>(scene);
  add<PhScheduleNode>(scene);
  EXPECT_EQ(phWhyNotRun(scene.rootContainer()), "");
  EXPECT_EQ(phReadGraph(scene.saveArchive(), "Hooks").error, "");

  auto *each = add<PhForEachNode>(scene);
  each->container().addNode(std::make_shared<PhScheduleNode>());
  EXPECT_NE(phWhyNotRun(scene.rootContainer()), "");
  EXPECT_NE(phReadGraph(scene.saveArchive(), "Hooks").error, "");
}

// ------------------------------------------------------------------- Mail

TEST_F(PhWorkflowTriggerTest, EachMailIsARunWithItsPicture) {
  const auto folder =
      std::filesystem::temp_directory_path() /
      std::format("ph-workflow-mail-{}",
                  std::chrono::steady_clock::now().time_since_epoch().count());
  std::filesystem::create_directories(folder);
  const auto write = [&](const char *name, const char *contents) {
    std::ofstream(folder / name, std::ios::binary) << contents;
    return (folder / name).string();
  };
  PhSettingsServer::section<PhCredentialSettings>()->secrets["mail"] = "secret";
  PhFakeImapServer server;
  server.tlsFromStart = true;
  server.certFile = write("cert.pem", kCertificate);
  server.keyFile = write("key.pem", kPrivateKey);
  auto mailbox = std::make_shared<PhMailboxResource>();
  mailbox->setHost("127.0.0.1");
  mailbox->setPort(server.port());
  mailbox->setSecurity(PhMailSecurity::Tls);
  mailbox->setVerifyCertificate(false);
  mailbox->setUser("lobby@example.com");
  mailbox->setCredential("mail");
  mailbox->setTimeout(5.0);

  PhImage picture;
  picture.resize(4, 2, PhPixelFormat::RGBA8);
  picture.fill(255, 0, 0);
  PhByteArray png;
  ASSERT_TRUE(picture.encode("png", png));
  for (int i = 1; i <= 3; ++i) {
    PhMailMessage message;
    message.from = {"", std::format("visitor{}@example.com", i)};
    message.to = {{"", "lobby@example.com"}};
    message.subject = std::format("Order {}", i);
    message.text = "Here";
    message.attachments = {
        {"photo.png", "image/png",
         std::string(reinterpret_cast<const char *>(png.data()), png.size()),
         ""}};
    server.deliver(phWriteMime(message));
  }
  server.start();

  PhGraphScene scene;
  scene.setName("Orders");
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *receive = add<PhMailReceiveNode>(scene);
  receive->setMailbox(mailbox);
  auto *output = add<PhGraphOutputNode>(scene);
  output->setOutputs({"subject (text)", "picture", "sender (text)"});
  auto *sender = add<PhFormatTextNode>(scene);
  sender->setFormat("{{from}}");
  wire(scene, receive, "subject", output, "subject");
  wire(scene, receive, "image", output, "picture");
  wire(scene, receive, "from", sender, "from");
  wire(scene, sender, "text", output, "sender");
  wire(scene, receive, "received", output, "finish");
  scene.load();
  scene.start();
  mailbox->enable();

  ASSERT_TRUE(playUntil(scene, [&] { return over("Orders") == 3; }));
  std::vector<std::string> subjects;
  for (const auto &run : runs().getRuns("Orders")) {
    EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
    subjects.push_back(
        phValueAt(run.output, "subject").value_or(PhVariant()).toString());
    EXPECT_EQ(phValueAt(run.input, "subject").value_or(PhVariant()).toString(),
              subjects.back());
    const auto picture =
        phValueAt(run.output, "picture").value_or(PhVariant()).getAs<PhImage>();
    ASSERT_TRUE(picture) << "the run is given the message, not only its event";
    EXPECT_EQ(picture->width(), 4);
  }
  std::ranges::sort(subjects);
  EXPECT_EQ(subjects,
            (std::vector<std::string>{"Order 1", "Order 2", "Order 3"}));
  scene.stop();
  while (mailbox->isEnabled())
    mailbox->disable();
  server.stop();
  std::error_code ec;
  std::filesystem::remove_all(folder, ec);
}

// --------------------------------------------------------------- Schedule

TEST_F(PhWorkflowTriggerTest, AScheduleFiresInAGraphThatPlays) {
  PhGraphScene scene;
  auto *schedule = add<PhScheduleNode>(scene);
  schedule->setInterval(0.05);
  scene.load();
  scene.start();
  const uint64_t before = schedule->findOutput("fired")->revision();
  ASSERT_TRUE(playUntil(scene, [&] {
    return schedule->findOutput("fired")->revision() >= before + 3;
  }));
  const double unix = schedule->findOutput("unix")->value().toDouble();
  EXPECT_GT(unix, 0.0);
  // What a run's record and a hole say of the time.
  EXPECT_EQ(
      phValueText(schedule->findOutput("time")->value()),
      PhDateTime::fromUnixSeconds(static_cast<int64_t>(unix)).toIso8601());
  EXPECT_TRUE(schedule->findOutput("next")->value().isValid());
  scene.stop();

  schedule->setCron("every minute");
  EXPECT_NE(schedule->findOutput("error")->value().toString(), "");
}

TEST_F(PhWorkflowTriggerTest, EachTimeOfAScheduleIsARun) {
  PhGraphScene scene;
  scene.setName("Ticks");
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *schedule = add<PhScheduleNode>(scene);
  schedule->setInterval(0.05);
  auto *output = add<PhGraphOutputNode>(scene);
  output->setOutputs({"unix (number)"});
  wire(scene, schedule, "unix", output, "unix");
  wire(scene, schedule, "fired", output, "finish");
  scene.load();
  scene.start();
  ASSERT_TRUE(playUntil(scene, [&] { return over("Ticks") >= 3; }));
  scene.stop();
  for (const auto &run : runs().getRuns("Ticks")) {
    if (!run.isOver())
      continue;
    EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
    EXPECT_EQ(phValueAt(run.output, "unix").value_or(PhVariant()).toDouble(),
              phValueAt(run.input, "unix").value_or(PhVariant()).toDouble());
  }
}
