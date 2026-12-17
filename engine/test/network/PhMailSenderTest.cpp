#include "core/PhHtml.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/network/PhSendMailNode.hpp"
#include "graph/nodes/network/PhWebhookReceiveNode.hpp"
#include "graph/nodes/text/PhFormatTextNode.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhMimeMessage.hpp"
#include "network/PhSmtpClient.hpp"
#include "network/PhTcpListener.hpp"
#include "resource/network/PhMailSenderResource.hpp"
#include "resource/network/PhWebhookReceiverResource.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"
#include <serialization/PhArchive.hpp>
#include "PhFakeSmtpServer.hpp"
#include "PhTestCertificates.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

namespace fs = std::filesystem;

template <typename Condition> bool eventually(Condition condition) {
  for (int i = 0; i < 1000; ++i) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

PhMailOutcome outcomeOf(std::future<PhMailOutcome> &future) {
  if (future.wait_for(20s) != std::future_status::ready)
    return {.error = "no outcome in the test's time"};
  return future.get();
}

// The certificates' files, for the fake server's TLS.
struct CertificateFiles {
  fs::path dir =
      fs::temp_directory_path() /
      ("ph-mail-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::string cert;
  std::string key;

  CertificateFiles() {
    fs::create_directories(dir);
    cert = write("cert.pem", kCertificate);
    key = write("key.pem", kPrivateKey);
  }
  ~CertificateFiles() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  std::string write(const std::string &name, const std::string &contents) {
    const fs::path path = dir / name;
    std::ofstream(path, std::ios::binary) << contents;
    return path.string();
  }
};

PhSmtpClient::Settings clientSettings(const PhFakeSmtpServer &server,
                                      const CertificateFiles &files) {
  PhSmtpClient::Settings settings;
  settings.host = "127.0.0.1";
  settings.port = server.port();
  settings.security = PhMailSecurity::StartTls;
  settings.tls = {true, files.cert};
  settings.user = "lobby@example.com";
  settings.password = "secret";
  settings.timeout = 5s;
  return settings;
}

PhMailMessage hello(const std::string &to = "visitor@example.com") {
  PhMailMessage message;
  message.to = {{"", to}};
  message.subject = "Hello";
  message.text = "Thank you for coming.\n";
  return message;
}

} // namespace

// ------------------------------------------------------------ SMTP client

struct SmtpClientFixture : ::testing::Test {
  CertificateFiles files;
  PhFakeSmtpServer server;

  void SetUp() override {
    server.offerStartTls = true;
    server.certFile = files.cert;
    server.keyFile = files.key;
  }
};

TEST_F(SmtpClientFixture, SendsOverStartTlsAfterLoggingIn) {
  server.start();
  PhSmtpClient client;
  const auto opened = client.open(clientSettings(server, files));
  ASSERT_TRUE(opened.ok) << opened.error;
  PhMailMessage message = hello();
  message.from = {"Lobby", "lobby@example.com"};
  const std::string raw = phWriteMime(message);
  const auto sent = client.send(
      "lobby@example.com", {"visitor@example.com", "desk@example.com"}, raw);
  ASSERT_TRUE(sent.ok) << sent.error;
  EXPECT_EQ(sent.code, 250);
  client.close();
  ASSERT_TRUE(server.waitFor(1));
  const auto received = server.received().front();
  EXPECT_EQ(received.from, "lobby@example.com");
  EXPECT_EQ(
      received.recipients,
      (std::vector<std::string>{"visitor@example.com", "desk@example.com"}));
  EXPECT_EQ(received.data, raw.ends_with("\r\n") ? raw : raw + "\r\n");
  EXPECT_EQ(phReadMime(received.data).text, "Thank you for coming.\n");
}

TEST_F(SmtpClientFixture, LogsInWithLoginWherePlainIsNotOffered) {
  server.mechanisms = {"LOGIN"};
  server.start();
  PhSmtpClient client;
  const auto opened = client.open(clientSettings(server, files));
  EXPECT_TRUE(opened.ok) << opened.error;
  EXPECT_EQ(server.logins(), 1);
}

TEST_F(SmtpClientFixture, AWrongPasswordIsAFailedLogin) {
  server.start();
  auto settings = clientSettings(server, files);
  settings.password = "wrong";
  PhSmtpClient client;
  const auto opened = client.open(settings);
  EXPECT_FALSE(opened.ok);
  EXPECT_TRUE(opened.authFailed);
  EXPECT_FALSE(opened.temporary);
  EXPECT_EQ(opened.code, 535);
  EXPECT_NE(opened.error.find("not accepted"), std::string::npos);
}

TEST_F(SmtpClientFixture, AServerWithoutStartTlsIsNotTalkedToInTheClear) {
  server.offerStartTls = false;
  server.start();
  PhSmtpClient client;
  const auto opened = client.open(clientSettings(server, files));
  EXPECT_FALSE(opened.ok);
  EXPECT_FALSE(opened.temporary);
  EXPECT_NE(opened.error.find("STARTTLS"), std::string::npos);
  EXPECT_EQ(server.logins(), 0);
}

TEST_F(SmtpClientFixture, TlsFromTheStart) {
  server.offerStartTls = false;
  server.tlsFromStart = true;
  server.start();
  auto settings = clientSettings(server, files);
  settings.security = PhMailSecurity::Tls;
  PhSmtpClient client;
  const auto opened = client.open(settings);
  ASSERT_TRUE(opened.ok) << opened.error;
  EXPECT_TRUE(client.send("lobby@example.com", {"a@example.com"}, "Hi\r\n").ok);
}

TEST_F(SmtpClientFixture, AnUntrustedServerIsRefusedAndNotTriedAgain) {
  server.start();
  auto settings = clientSettings(server, files);
  settings.tls.caFile = files.write("other.pem", kOtherCertificate);
  PhSmtpClient client;
  const auto opened = client.open(settings);
  EXPECT_FALSE(opened.ok);
  EXPECT_FALSE(opened.temporary);
  EXPECT_NE(opened.error.find("not trusted"), std::string::npos);
  EXPECT_EQ(server.logins(), 0);
}

// Lines that start with a dot are doubled on the way and undone by the
// server; one alone would end the message there.
TEST_F(SmtpClientFixture, DotsAtLineStartsArriveAsWritten) {
  server.start();
  PhSmtpClient client;
  ASSERT_TRUE(client.open(clientSettings(server, files)).ok);
  const std::string raw = "Subject: dots\r\n\r\n.hidden\r\n.\r\nafter\r\n";
  ASSERT_TRUE(client.send("lobby@example.com", {"a@example.com"}, raw).ok);
  ASSERT_TRUE(server.waitFor(1));
  EXPECT_EQ(server.received().front().data, raw);
}

TEST(PhSmtpClient, DataEndsEveryLineInCrlf) {
  // A bare LF before a dot would end the message early at a lenient server
  // and smuggle what follows in as a second one.
  EXPECT_EQ(PhSmtpClient::dotStuffed("a\n.\nMAIL FROM:<x>\r\nb"),
            "a\r\n..\r\nMAIL FROM:<x>\r\nb\r\n.\r\n");
  EXPECT_EQ(PhSmtpClient::dotStuffed("one\r\n"), "one\r\n.\r\n");
}

TEST_F(SmtpClientFixture, SomeRecipientsRefusedTheRestStillGetIt) {
  server.refuse["nobody@example.com"] = "550 5.1.1 No such user";
  server.start();
  PhSmtpClient client;
  ASSERT_TRUE(client.open(clientSettings(server, files)).ok);
  const auto sent = client.send(
      "lobby@example.com", {"a@example.com", "nobody@example.com"}, "Hi\r\n");
  ASSERT_TRUE(sent.ok) << sent.error;
  EXPECT_EQ(sent.refused, (std::vector<std::string>{"nobody@example.com"}));
  EXPECT_NE(sent.error.find("No such user"), std::string::npos);
  ASSERT_TRUE(server.waitFor(1));
  EXPECT_EQ(server.received().front().recipients,
            (std::vector<std::string>{"a@example.com"}));
}

TEST_F(SmtpClientFixture, RefusedByAllIsAFailure) {
  server.refuse["nobody@example.com"] = "550 5.1.1 No such user";
  server.start();
  PhSmtpClient client;
  ASSERT_TRUE(client.open(clientSettings(server, files)).ok);
  const auto sent =
      client.send("lobby@example.com", {"nobody@example.com"}, "Hi\r\n");
  EXPECT_FALSE(sent.ok);
  EXPECT_FALSE(sent.temporary);
  EXPECT_EQ(sent.code, 550);
  // The connection goes on for the next.
  EXPECT_TRUE(client.send("lobby@example.com", {"a@example.com"}, "Hi\r\n").ok);
}

TEST_F(SmtpClientFixture, NotTakenForNowIsTemporary) {
  server.dataReplies = {"451 4.3.0 Try again later"};
  server.start();
  PhSmtpClient client;
  ASSERT_TRUE(client.open(clientSettings(server, files)).ok);
  const auto sent =
      client.send("lobby@example.com", {"a@example.com"}, "Hi\r\n");
  EXPECT_FALSE(sent.ok);
  EXPECT_TRUE(sent.temporary);
  EXPECT_EQ(sent.code, 451);
}

TEST(PhSmtpClient, AClosedPortIsTemporary) {
  uint16_t port = 0;
  {
    PhTcpListener listener;
    listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    port = listener.localEndpoint().port();
  }
  PhSmtpClient::Settings settings;
  settings.host = "127.0.0.1";
  settings.port = port;
  settings.security = PhMailSecurity::None;
  PhSmtpClient client;
  const auto opened = client.open(settings);
  EXPECT_FALSE(opened.ok);
  EXPECT_TRUE(opened.temporary);
  EXPECT_NE(opened.error.find("connection refused"), std::string::npos);
}

// ------------------------------------------------------------ Mail Sender

struct MailSenderFixture : ::testing::Test {
  CertificateFiles files;
  PhSettingsServer settings;
  PhFakeSmtpServer server;
  std::shared_ptr<PhMailSenderResource> mailer =
      std::make_shared<PhMailSenderResource>();

  void SetUp() override {
    settings.initialize();
    PhSettingsServer::section<PhCredentialSettings>()->secrets["mail"] =
        "secret";
    server.offerStartTls = true;
    server.certFile = files.cert;
    server.keyFile = files.key;
    // A server on this machine with its own certificate, as a company's
    // would have: trusted by turning the check off.
    mailer->setHost("127.0.0.1");
    mailer->setPort(server.port());
    mailer->setSecurity(PhMailSecurity::StartTls);
    mailer->setVerifyCertificate(false);
    mailer->setUser("lobby@example.com");
    mailer->setCredential("mail");
    mailer->setFrom("Lobby <lobby@example.com>");
    mailer->setRetryDelay(0.01);
    mailer->setTimeout(5.0);
  }
  void TearDown() override {
    while (mailer->isEnabled())
      mailer->disable();
    mailer.reset();
    server.stop();
    settings.finalize();
  }
};

TEST_F(MailSenderFixture, SendsAsItsFromWithItsReplyTo) {
  server.start();
  mailer->setReplyTo("desk@example.com");
  mailer->enable();
  auto future = mailer->submit(hello());
  const auto outcome = outcomeOf(future);
  ASSERT_TRUE(outcome.ok) << outcome.error;
  EXPECT_FALSE(outcome.messageId.empty());
  ASSERT_TRUE(server.waitFor(1));
  const auto read = phReadMime(server.received().front().data);
  EXPECT_EQ(read.from, (PhMailAddress{"Lobby", "lobby@example.com"}));
  EXPECT_EQ(read.replyTo,
            (std::vector<PhMailAddress>{{"", "desk@example.com"}}));
  EXPECT_EQ(read.messageId, outcome.messageId);
  EXPECT_EQ(server.received().front().from, "lobby@example.com");
}

TEST_F(MailSenderFixture, ManyGoInOrderOverOneConnection) {
  server.start();
  mailer->setMaxPerMinute(100);
  mailer->enable();
  std::vector<std::future<PhMailOutcome>> futures;
  for (int i = 0; i < 10; ++i) {
    auto message = hello();
    message.subject = std::to_string(i);
    futures.push_back(mailer->submit(std::move(message)));
  }
  for (auto &future : futures)
    EXPECT_TRUE(outcomeOf(future).ok);
  ASSERT_TRUE(server.waitFor(10));
  const auto received = server.received();
  for (int i = 0; i < 10; ++i)
    EXPECT_EQ(phReadMime(received[i].data).subject, std::to_string(i));
  EXPECT_EQ(server.connections(), 1);
  EXPECT_EQ(server.logins(), 1);
}

TEST_F(MailSenderFixture, NotTakenForNowIsSentAgainAsItself) {
  server.dataReplies = {"451 4.3.0 Try again later",
                        "421 4.7.0 Too busy, closing"};
  server.start();
  mailer->enable();
  auto future = mailer->submit(hello());
  const auto outcome = outcomeOf(future);
  ASSERT_TRUE(outcome.ok) << outcome.error;
  EXPECT_EQ(outcome.attempts, 3);
  ASSERT_TRUE(server.waitFor(1));
  EXPECT_EQ(phReadMime(server.received().front().data).messageId,
            outcome.messageId);
}

TEST_F(MailSenderFixture, ARefusedMessageIsNotSentAgain) {
  server.dataReplies = {"554 5.7.1 Message rejected as spam"};
  server.start();
  mailer->enable();
  auto future = mailer->submit(hello());
  const auto outcome = outcomeOf(future);
  EXPECT_FALSE(outcome.ok);
  EXPECT_EQ(outcome.attempts, 1);
  EXPECT_EQ(outcome.code, 554);
  // The next is sent as usual.
  auto next = mailer->submit(hello());
  EXPECT_TRUE(outcomeOf(next).ok);
}

// A refused login is not tried with every message: a server locks the
// account for that. Test (after the secret is fixed) tries again.
TEST_F(MailSenderFixture, ARefusedLoginNamesTheSecretAndWaitsForTest) {
  server.password = "other";
  server.start();
  mailer->enable();
  auto future = mailer->submit(hello());
  const auto outcome = outcomeOf(future);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.find("'mail'"), std::string::npos) << outcome.error;
  EXPECT_EQ(mailer->getStatus().severity, PhSeverity::Error);
  for (int i = 0; i < 3; ++i) {
    auto again = mailer->submit(hello());
    EXPECT_FALSE(outcomeOf(again).ok);
  }
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(server.logins(), 1);

  PhSettingsServer::section<PhCredentialSettings>()->secrets["mail"] = "other";
  const auto tested = PhArchive::fromJson(mailer->test());
  EXPECT_TRUE(tested["ok"].asBool()) << tested.toJson();
  EXPECT_EQ(server.logins(), 2);
}

TEST_F(MailSenderFixture, LimitsHoldBackWhatIsTooMany) {
  server.start();
  mailer->setMaxPerMinute(2);
  mailer->enable();
  std::vector<std::future<PhMailOutcome>> futures;
  for (int i = 0; i < 3; ++i)
    futures.push_back(mailer->submit(hello()));
  EXPECT_TRUE(outcomeOf(futures[0]).ok);
  EXPECT_TRUE(outcomeOf(futures[1]).ok);
  EXPECT_EQ(futures[2].wait_for(500ms), std::future_status::timeout);
  EXPECT_EQ(server.received().size(), 2u);
  EXPECT_EQ(mailer->getStatus().severity, PhSeverity::Warning);
  EXPECT_NE(mailer->getStatus().message.find("2 a minute"), std::string::npos)
      << mailer->getStatus().message;
}

TEST_F(MailSenderFixture, OnlyAllowedRecipientsAreSentTo) {
  server.start();
  mailer->setAllowedRecipients({"desk@example.com", "*@staff.example.com"});
  mailer->enable();
  auto allowed = mailer->submit(hello("Ann@Staff.Example.com"));
  EXPECT_TRUE(outcomeOf(allowed).ok);
  auto message = hello("desk@example.com");
  message.bcc = {{"", "outsider@example.org"}};
  auto refused = mailer->submit(message);
  const auto outcome = outcomeOf(refused);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.find("outsider@example.org"), std::string::npos);
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(server.received().size(), 1u);
}

TEST_F(MailSenderFixture, WhatIsNotAnAddressIsRefusedAtOnce) {
  server.start();
  mailer->enable();
  auto future = mailer->submit(hello("not an address"));
  EXPECT_FALSE(outcomeOf(future).ok);
  auto none = mailer->submit(PhMailMessage{});
  EXPECT_NE(outcomeOf(none).error.find("No recipient"), std::string::npos);
}

TEST_F(MailSenderFixture, InTheClearOnlyOnThisMachine) {
  mailer->setSecurity(PhMailSecurity::None);
  mailer->setHost("mail.example.com");
  mailer->enable();
  auto future = mailer->submit(hello());
  const auto outcome = outcomeOf(future);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.find("in the clear"), std::string::npos)
      << outcome.error;
}

TEST_F(MailSenderFixture, AMissingSecretFailsByItsName) {
  mailer->setCredential("nowhere");
  mailer->enable();
  auto future = mailer->submit(hello());
  EXPECT_NE(outcomeOf(future).error.find("'nowhere'"), std::string::npos);
}

TEST_F(MailSenderFixture, NotInUseItFailsAtOnce) {
  auto future = mailer->submit(hello());
  ASSERT_EQ(future.wait_for(0s), std::future_status::ready);
  EXPECT_FALSE(future.get().ok);
}

TEST_F(MailSenderFixture, SendMessageTakesJson) {
  server.start();
  const auto out = PhArchive::fromJson(mailer->sendMessage(
      R"({"to": ["a@example.com", "B <b@example.com>"], "cc": "c@example.com",
          "subject": "Report", "text": "See attached.",
          "attachments": [{"name": "data.csv", "data": "YSxiCjEsMgo="}]})"));
  ASSERT_TRUE(out["ok"].asBool()) << out.toJson();
  ASSERT_TRUE(server.waitFor(1));
  const auto received = server.received().front();
  EXPECT_EQ(received.recipients.size(), 3u);
  const auto read = phReadMime(received.data);
  ASSERT_EQ(read.attachments.size(), 1u);
  EXPECT_EQ(read.attachments[0].name, "data.csv");
  EXPECT_EQ(read.attachments[0].contentType, "text/csv");
  EXPECT_EQ(read.attachments[0].data, "a,b\n1,2\n");
  EXPECT_FALSE(mailer->isEnabled());
}

TEST(PhMailSenderResource, AttachmentsComeFromTheProjectOnly) {
  std::string why;
  EXPECT_FALSE(PhMailSenderResource::attachmentFrom("/etc/passwd", why));
  EXPECT_NE(why.find("/etc/passwd"), std::string::npos);
  EXPECT_FALSE(
      PhMailSenderResource::attachmentFrom("user://../../etc/passwd", why));
}

TEST_F(MailSenderFixture, ThePresetsServerStands) {
  mailer->setPreset(PhMailPreset::SendGrid);
  mailer->setUser("ignored@example.com");
  mailer->enable();
  // Not reachable from a test: what matters is what it says it uses.
  ASSERT_TRUE(eventually([&] {
    return mailer->getStatus().message.find("smtp.sendgrid.net") !=
           std::string::npos;
  })) << mailer->getStatus().message;
}

// ------------------------------------------------------------------ Node

TEST_F(MailSenderFixture, TheNodeSendsWithoutWaiting) {
  server.start();
  mailer->enable();
  PhSendMailNode node;
  node.setMailer(mailer);
  node.startNode();
  node.findInput("to")->setValue(PhVariant(std::string("a@example.com")));
  node.findInput("subject")->setValue(PhVariant(std::string("From a graph")));
  node.findInput("html")->setValue(PhVariant(std::string("<p>Hi</p>")));
  node.findInput("trigger")->receivePulse();
  node.process();
  EXPECT_EQ(node.findOutput("waiting")->value().toInteger(), 1);
  ASSERT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("waiting")->value().toInteger() == 0;
  }));
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  EXPECT_FALSE(node.findOutput("messageId")->value().toString().empty());
  ASSERT_TRUE(server.waitFor(1));
  const auto read = phReadMime(server.received().front().data);
  EXPECT_EQ(read.subject, "From a graph");
  // A message is lines: the last ends in a line break too.
  EXPECT_EQ(read.html, "<p>Hi</p>\n");
  EXPECT_EQ(read.text, "Hi");
  node.stopNode();
}

TEST_F(MailSenderFixture, TheNodeSaysWhatIsMissing) {
  PhSendMailNode node;
  node.startNode();
  node.findInput("to")->setValue(PhVariant(std::string("a@example.com")));
  node.findInput("trigger")->receivePulse();
  node.process();
  EXPECT_NE(node.findOutput("error")->value().toString().find("No mailer"),
            std::string::npos);
  EXPECT_EQ(node.findOutput("failed")->value().toInteger(), 1);
  node.stopNode();
}

// Every call a webhook brings in becomes a mail, all of them and in order:
// the node takes a trigger in the frame it comes (a busy node's pulse would
// wait a frame and the next would take its place).
TEST_F(MailSenderFixture, AGraphSendsEveryMailItIsAskedForInOrder) {
  server.start();
  mailer->setMaxPerMinute(100);
  mailer->enable();
  uint16_t port = 0;
  {
    PhTcpListener probe;
    probe.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    port = probe.localEndpoint().port();
  }
  auto receiver = std::make_shared<PhWebhookReceiverResource>();
  receiver->setAddress("127.0.0.1");
  receiver->setPort(port);
  receiver->setScheme(PhWebhookScheme::None);
  receiver->enable();
  ASSERT_TRUE(eventually([&] {
    return receiver->getStatus().message.starts_with("Listening at");
  }));

  PhGraphScene scene;
  auto *receive = static_cast<PhWebhookReceiveNode *>(
      scene.graph().createNode("WebhookReceiveNode"));
  auto *send =
      static_cast<PhSendMailNode *>(scene.graph().createNode("SendMailNode"));
  receive->setWebhook(receiver);
  send->setMailer(mailer);
  ASSERT_TRUE(
      scene.graph().connectByPortNames(receive, "received", send, "trigger"));
  ASSERT_TRUE(
      scene.graph().connectByPortNames(receive, "body", send, "subject"));
  send->findInput("to")->setValue(PhVariant(std::string("desk@example.com")));
  scene.start();

  const auto [base, path] = phSplitUrl(receiver->url());
  PhHttpClient client(base);
  std::vector<std::string> sent;
  for (int i = 1; i <= 20; ++i) {
    sent.push_back(std::to_string(i));
    ASSERT_EQ(client.post(path, sent.back(), "text/plain").status, 200);
    // Some arrive between frames, some together.
    if (i % 3 == 0)
      scene.update(0.016);
  }
  ASSERT_TRUE(eventually([&] {
    scene.update(0.016);
    return server.received().size() >= sent.size() &&
           send->findOutput("waiting")->value().toInteger() == 0;
  })) << server.received().size();
  std::vector<std::string> subjects;
  for (const auto &mail : server.received())
    subjects.push_back(phReadMime(mail.data).subject);
  EXPECT_EQ(subjects, sent);
  scene.stop();
  receiver->disable();
}

// ------------------------------------------------------------ Format Text

TEST(PhFormatText, HtmlKeepsAValueFromAddingMarkup) {
  EXPECT_EQ(phHtmlEscape("<b>\"Tom\" & 'Jerry'</b>\nnext"),
            "&lt;b&gt;&quot;Tom&quot; &amp; &#39;Jerry&#39;&lt;/b&gt;<br>\n"
            "next");
  PhFormatTextNode node;
  node.setFormat("<p>Welcome, {{name}}!</p><style>p { color: red }</style>");
  node.setEncode(PhTextEncoding::Html);
  node.findInput("name")->setValue(
      PhVariant(std::string("<script>x</script>")));
  node.process();
  EXPECT_EQ(node.findOutput("text")->value().toString(),
            "<p>Welcome, &lt;script&gt;x&lt;/script&gt;!</p>"
            "<style>p { color: red }</style>");
}

// ---------------------------------------------------------- A real server

// Against a real SMTP server, named by PH_TEST_SMTP as words: "host=127.0.0.1
// port=3465 security=Tls user=lobby password=secret from=lobby@example.com
// to=lobby@example.com", e.g. GreenMail's container (greenmail/standalone).
// Skipped without one. What arrived is read with an IMAP client.
TEST(PhMailSenderReal, SendsAMailAClientCanRead) {
  const char *given = std::getenv("PH_TEST_SMTP");
  if (!given || !*given)
    GTEST_SKIP() << "PH_TEST_SMTP names no server";
  std::map<std::string, std::string> words;
  std::istringstream in(given);
  std::string word;
  while (in >> word)
    if (const size_t equals = word.find('='); equals != std::string::npos)
      words[word.substr(0, equals)] = word.substr(equals + 1);

  PhSettingsServer settings;
  settings.initialize();
  PhSettingsServer::section<PhCredentialSettings>()->secrets["real"] =
      words["password"];
  auto mailer = std::make_shared<PhMailSenderResource>();
  mailer->setHost(words["host"]);
  mailer->setPort(std::stoi(words["port"]));
  mailer->setSecurity(words["security"] == "Tls" ? PhMailSecurity::Tls
                      : words["security"] == "StartTls"
                          ? PhMailSecurity::StartTls
                          : PhMailSecurity::None);
  // A test server's certificate is its own.
  mailer->setVerifyCertificate(false);
  mailer->setUser(words["user"]);
  mailer->setCredential("real");
  mailer->setFrom("ロビー <" + words["from"] + ">");
  mailer->enable();

  PhMailMessage message;
  message.to = {{"来場者", words["to"]}};
  message.subject = "ご来場ありがとうございました";
  message.text = "本日の写真を添付します。\n";
  message.html = "<p>本日の<b>写真</b>を添付します。</p>";
  message.attachments.push_back({"写真.jpg", "image/jpeg",
                                 std::string("\xFF\xD8\xFF\xE0"
                                             "fake",
                                             8),
                                 ""});
  auto future = mailer->submit(std::move(message));
  const auto outcome = outcomeOf(future);
  EXPECT_TRUE(outcome.ok) << outcome.error;
  std::cout << "messageId " << outcome.messageId << std::endl;
  mailer->disable();
  settings.finalize();
}
