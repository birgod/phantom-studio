#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/network/PhMailReceiveNode.hpp"
#include "graph/nodes/network/PhReadMailNode.hpp"
#include "graph/nodes/network/PhSendMailNode.hpp"
#include "graph/nodes/network/PhWebhookReceiveNode.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhImapClient.hpp"
#include "network/PhMimeMessage.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhWebhook.hpp"
#include "os/PhFilePath.hpp"
#include "resource/network/PhMailSenderResource.hpp"
#include "resource/network/PhMailboxResource.hpp"
#include "resource/network/PhWebhookReceiverResource.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"
#include <serialization/PhArchive.hpp>
#include "PhFakeImapServer.hpp"
#include "PhFakeSmtpServer.hpp"
#include "PhTestCertificates.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

namespace fs = std::filesystem;

template <typename Condition>
bool eventually(Condition condition, std::chrono::milliseconds within = 10s) {
  const auto until = std::chrono::steady_clock::now() + within;
  while (std::chrono::steady_clock::now() < until) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

struct TempFolder {
  fs::path dir =
      fs::temp_directory_path() /
      ("ph-mailbox-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempFolder() { fs::create_directories(dir); }
  ~TempFolder() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  std::string write(const std::string &name, const std::string &contents) {
    const fs::path path = dir / name;
    std::ofstream(path, std::ios::binary) << contents;
    return path.string();
  }
};

// A message as a sender would write it.
std::string mail(const std::string &from, const std::string &subject,
                 const std::string &text = "Hello",
                 std::vector<PhMailAttachment> attachments = {}) {
  PhMailMessage message;
  message.from = phParseMailAddresses(from).front();
  message.to = {{"", "lobby@example.com"}};
  message.subject = subject;
  message.text = text;
  message.attachments = std::move(attachments);
  return phWriteMime(message);
}

std::vector<std::string>
subjectsOf(const std::vector<std::shared_ptr<const PhReceivedMail>> &mails) {
  std::vector<std::string> out;
  for (const auto &mail : mails)
    out.push_back(mail->message.subject);
  return out;
}

} // namespace

// --------------------------------------------------------------- MIME helpers

TEST(PhMailHelpers, FolderNamesAreModifiedUtf7) {
  // Gmail's "All Mail" in Japanese, as Gmail lists it.
  EXPECT_EQ(PhImapClient::encodeFolder("[Gmail]/すべてのメール"),
            "[Gmail]/&MFkweTBmMG4w4TD8MOs-");
  EXPECT_EQ(PhImapClient::decodeFolder("[Gmail]/&MFkweTBmMG4w4TD8MOs-"),
            "[Gmail]/すべてのメール");
  EXPECT_EQ(PhImapClient::encodeFolder("Tom & Jerry"), "Tom &- Jerry");
  EXPECT_EQ(PhImapClient::decodeFolder("Tom &- Jerry"), "Tom & Jerry");
  EXPECT_EQ(PhImapClient::decodeFolder(PhImapClient::encodeFolder("注文/😀")),
            "注文/😀");
  EXPECT_EQ(PhImapClient::quoted("a\"b\\c\r\nd"), "\"a\\\"b\\\\cd\"");
}

TEST(PhMailHelpers, AuthenticatedIsWhatTheServerVouchesFor) {
  PhMailMessage message;
  message.from = {"", "shop@example.com"};
  EXPECT_FALSE(phMailAuthenticated(message));
  message.headers = {{"Authentication-Results",
                      "mx.google.com; dkim=pass header.i=@example.com; "
                      "spf=pass smtp.mailfrom=shop@example.com; dmarc=pass "
                      "(p=NONE) header.from=example.com"}};
  EXPECT_TRUE(phMailAuthenticated(message));
  // DKIM of another domain says nothing of this From.
  message.headers = {{"Authentication-Results",
                      "mx.example; dkim=pass header.d=attacker.test; "
                      "spf=pass; dmarc=fail header.from=example.com"}};
  EXPECT_FALSE(phMailAuthenticated(message));
  message.headers = {{"Authentication-Results",
                      "mx.example; dkim=pass (good) header.d=example.com"}};
  EXPECT_TRUE(phMailAuthenticated(message));
  // The topmost one counts: the receiving server's.
  message.headers = {
      {"Authentication-Results", "mx.example; dmarc=fail"},
      {"Authentication-Results", "forged; dmarc=pass"},
  };
  EXPECT_FALSE(phMailAuthenticated(message));
}

TEST(PhMailHelpers, AReplyGoesBackInTheSameThread) {
  PhMailMessage original = phReadMime(mail("Ann <ann@example.com>", "注文"));
  original.messageId = "first@example.com";
  const PhMailMessage read = phMailFromJson(phMailJson(original));
  EXPECT_EQ(read.from, original.from);
  EXPECT_EQ(read.subject, "注文");
  EXPECT_EQ(read.messageId, "first@example.com");

  const PhMailMessage reply = phMailReply(read);
  EXPECT_EQ(reply.to, (std::vector<PhMailAddress>{{"Ann", "ann@example.com"}}));
  EXPECT_EQ(reply.subject, "Re: 注文");
  EXPECT_EQ(reply.inReplyTo, "first@example.com");
  EXPECT_EQ(reply.references, (std::vector<std::string>{"first@example.com"}));
  // Replied to again: one Re:, the thread grows.
  PhMailMessage second = reply;
  second.from = {"", "lobby@example.com"};
  second.replyTo = {{"", "desk@example.com"}};
  second.messageId = "second@example.com";
  const PhMailMessage again = phMailReply(second);
  EXPECT_EQ(again.subject, "Re: 注文");
  EXPECT_EQ(again.to, (std::vector<PhMailAddress>{{"", "desk@example.com"}}));
  EXPECT_EQ(again.references, (std::vector<std::string>{"first@example.com",
                                                        "second@example.com"}));
}

// ----------------------------------------------------------- IMAP client

struct ImapClientFixture : ::testing::Test {
  TempFolder files;
  std::string cert = files.write("cert.pem", kCertificate);
  std::string key = files.write("key.pem", kPrivateKey);
  PhFakeImapServer server;

  void SetUp() override {
    server.certFile = cert;
    server.keyFile = key;
  }

  PhImapClient::Settings settings(PhMailSecurity security) const {
    PhImapClient::Settings s;
    s.host = "127.0.0.1";
    s.port = server.port();
    s.security = security;
    s.tls.verify = false;
    s.user = "lobby@example.com";
    s.password = "secret";
    s.timeout = 5s;
    return s;
  }
};

TEST_F(ImapClientFixture, ReadsWhatIsUnreadAndMarksIt) {
  server.tlsFromStart = true;
  const uint32_t first = server.deliver(mail("a@example.com", "One"));
  const uint32_t second =
      server.deliver(mail("b@example.com", "二通目", "日本語の本文"));
  server.markSeen(first);
  server.start();

  PhImapClient client;
  ASSERT_TRUE(client.open(settings(PhMailSecurity::Tls)).ok);
  EXPECT_TRUE(client.has("IDLE"));
  PhImapClient::Folder folder;
  ASSERT_TRUE(client.select("INBOX", folder).ok);
  EXPECT_EQ(folder.exists, 2u);
  EXPECT_EQ(folder.uidValidity, 1u);
  EXPECT_EQ(folder.uidNext, 3u);

  std::vector<uint32_t> uids;
  ASSERT_TRUE(client.search("UNSEEN UID 1:*", uids).ok);
  EXPECT_EQ(uids, (std::vector<uint32_t>{second}));
  PhImapClient::Fetched fetched;
  ASSERT_TRUE(client.fetch(second, 1 << 20, fetched).ok);
  EXPECT_EQ(fetched.uid, second);
  EXPECT_TRUE(fetched.whole);
  const auto read = phReadMime(fetched.raw);
  EXPECT_EQ(read.subject, "二通目");
  EXPECT_EQ(read.text, "日本語の本文");
  // Fetching does not mark it read; marking does.
  EXPECT_FALSE(server.seen(second));
  ASSERT_TRUE(client.markSeen(second).ok);
  EXPECT_TRUE(server.seen(second));
  client.close();
}

TEST_F(ImapClientFixture, LogsInWithLoginWherePlainIsNotOffered) {
  server.plain = false;
  server.password = "se\"cr\\et";
  server.start();
  PhImapClient client;
  auto s = settings(PhMailSecurity::None);
  s.password = server.password;
  const auto opened = client.open(s);
  EXPECT_TRUE(opened.ok) << opened.error;
}

TEST_F(ImapClientFixture, AWrongPasswordIsAFailedLogin) {
  server.start();
  PhImapClient client;
  auto s = settings(PhMailSecurity::None);
  s.password = "wrong";
  const auto opened = client.open(s);
  EXPECT_FALSE(opened.ok);
  EXPECT_TRUE(opened.authFailed);
  EXPECT_NE(opened.error.find("AUTHENTICATIONFAILED"), std::string::npos);
}

TEST_F(ImapClientFixture, StartTlsIsRequiredOnceChosen) {
  server.start();
  PhImapClient client;
  const auto opened = client.open(settings(PhMailSecurity::StartTls));
  EXPECT_FALSE(opened.ok);
  EXPECT_NE(opened.error.find("STARTTLS"), std::string::npos);
  EXPECT_EQ(server.logins(), 0);

  server.stop();
  PhFakeImapServer secured;
  secured.offerStartTls = true;
  secured.certFile = cert;
  secured.keyFile = key;
  secured.start();
  auto s = settings(PhMailSecurity::StartTls);
  s.port = secured.port();
  const auto again = client.open(s);
  EXPECT_TRUE(again.ok) << again.error;
}

TEST_F(ImapClientFixture, MovesMakeTheFolderFirst) {
  const uint32_t uid = server.deliver(mail("a@example.com", "One"));
  server.start();
  PhImapClient client;
  ASSERT_TRUE(client.open(settings(PhMailSecurity::None)).ok);
  PhImapClient::Folder folder;
  ASSERT_TRUE(client.select("INBOX", folder).ok);
  const auto moved = client.move(uid, "処理済み");
  ASSERT_TRUE(moved.ok) << moved.error;
  EXPECT_TRUE(server.messages().empty());
  const auto there = server.messages(PhImapClient::encodeFolder("処理済み"));
  ASSERT_EQ(there.size(), 1u);
  EXPECT_EQ(phReadMime(there.front().raw).subject, "One");
}

TEST_F(ImapClientFixture, WithoutMoveItCopiesAndTakesAway) {
  server.moves = false;
  const uint32_t uid = server.deliver(mail("a@example.com", "One"));
  server.deliver(mail("a@example.com", "Two"));
  server.start();
  PhImapClient client;
  ASSERT_TRUE(client.open(settings(PhMailSecurity::None)).ok);
  PhImapClient::Folder folder;
  ASSERT_TRUE(client.select("INBOX", folder).ok);
  ASSERT_TRUE(client.move(uid, "Processed").ok);
  ASSERT_EQ(server.messages().size(), 1u);
  EXPECT_EQ(phReadMime(server.messages().front().raw).subject, "Two");
  EXPECT_EQ(server.messages("Processed").size(), 1u);
}

TEST_F(ImapClientFixture, ALargeMessageComesWithItsHeaderAlone) {
  const uint32_t uid =
      server.deliver(mail("a@example.com", "Large", std::string(5000, 'x')));
  server.start();
  PhImapClient client;
  ASSERT_TRUE(client.open(settings(PhMailSecurity::None)).ok);
  PhImapClient::Folder folder;
  ASSERT_TRUE(client.select("INBOX", folder).ok);
  PhImapClient::Fetched fetched;
  ASSERT_TRUE(client.fetch(uid, 1000, fetched).ok);
  EXPECT_FALSE(fetched.whole);
  EXPECT_GT(fetched.size, 5000u);
  const auto read = phReadMime(fetched.raw);
  EXPECT_EQ(read.subject, "Large");
  EXPECT_TRUE(read.text.empty());
}

TEST_F(ImapClientFixture, IdleHearsOfWhatArrives) {
  server.start();
  PhImapClient client;
  ASSERT_TRUE(client.open(settings(PhMailSecurity::None)).ok);
  PhImapClient::Folder folder;
  ASSERT_TRUE(client.select("INBOX", folder).ok);
  ASSERT_TRUE(client.idleStart().ok);
  ASSERT_TRUE(server.waitIdling());
  bool arrived = false;
  ASSERT_TRUE(client.idleWait(50ms, arrived).ok);
  EXPECT_FALSE(arrived);
  server.deliver(mail("a@example.com", "Now"));
  ASSERT_TRUE(
      eventually([&] { return client.idleWait(50ms, arrived).ok && arrived; }));
  ASSERT_TRUE(client.idleDone().ok);
  std::vector<uint32_t> uids;
  ASSERT_TRUE(client.search("UNSEEN", uids).ok);
  EXPECT_EQ(uids.size(), 1u);
}

// --------------------------------------------------------------- Mailbox

struct MailboxFixture : ::testing::Test {
  TempFolder files;
  PhSettingsServer settings;
  PhFakeImapServer server;
  std::shared_ptr<PhMailboxResource> mailbox =
      std::make_shared<PhMailboxResource>();

  void SetUp() override {
    settings.initialize();
    PhSettingsServer::section<PhCredentialSettings>()->secrets["mail"] =
        "secret";
    server.tlsFromStart = true;
    server.certFile = files.write("cert.pem", kCertificate);
    server.keyFile = files.write("key.pem", kPrivateKey);
    mailbox->setHost("127.0.0.1");
    mailbox->setPort(server.port());
    mailbox->setSecurity(PhMailSecurity::Tls);
    mailbox->setVerifyCertificate(false);
    mailbox->setUser("lobby@example.com");
    mailbox->setCredential("mail");
    mailbox->setTimeout(5.0);
  }
  void TearDown() override {
    while (mailbox->isEnabled())
      mailbox->disable();
    mailbox.reset();
    server.stop();
    settings.finalize();
  }

  // What `listener` has, once there are `count`.
  static std::vector<std::shared_ptr<const PhReceivedMail>>
  takeAll(PhMailListener &listener, size_t count) {
    std::vector<std::shared_ptr<const PhReceivedMail>> all;
    eventually([&] {
      for (auto &mail : listener.take())
        all.push_back(std::move(mail));
      return all.size() >= count;
    });
    return all;
  }
};

TEST_F(MailboxFixture, TakesWhatIsUnreadAndWhatArrivesThenMarksIt) {
  const uint32_t old = server.deliver(mail("a@example.com", "Read already"));
  server.markSeen(old);
  const uint32_t waiting = server.deliver(mail("a@example.com", "Waiting"));
  server.start();
  auto listener = mailbox->listen({});
  mailbox->enable();
  auto taken = takeAll(*listener, 1);
  ASSERT_EQ(subjectsOf(taken), (std::vector<std::string>{"Waiting"}));
  EXPECT_TRUE(eventually([&] { return server.seen(waiting); }));
  // A certificate it does not check is said.
  EXPECT_EQ(mailbox->getStatus().severity, PhSeverity::Warning);
  EXPECT_EQ(mailbox->getStatus().message,
            "Watching INBOX of lobby@example.com (IDLE): its certificate is "
            "not checked");

  // While it idles, one that comes is taken at once.
  ASSERT_TRUE(server.waitIdling());
  const uint32_t now = server.deliver(mail("b@example.com", "Now"));
  taken = takeAll(*listener, 1);
  ASSERT_EQ(subjectsOf(taken), (std::vector<std::string>{"Now"}));
  EXPECT_EQ(taken.front()->uid, now);
  EXPECT_EQ(taken.front()->folder, "INBOX");
  EXPECT_FALSE(taken.front()->authenticated);
  EXPECT_TRUE(eventually([&] { return server.seen(now); }));

  const auto recent = PhArchive::fromJson(mailbox->recent());
  ASSERT_EQ(recent.size(), 2u);
  EXPECT_EQ(recent[1]["subject"], "Now");
  EXPECT_EQ(recent[1]["fromAddress"], "b@example.com");
}

TEST_F(MailboxFixture, NewLeavesTheMailboxAsItIs) {
  const uint32_t before = server.deliver(mail("a@example.com", "Before"));
  server.start();
  mailbox->setTake(PhMailTake::New);
  mailbox->setAfterTaking(PhMailAfterTaking::Leave);
  auto listener = mailbox->listen({});
  mailbox->enable();
  ASSERT_TRUE(server.waitIdling());
  const uint32_t after = server.deliver(mail("a@example.com", "After"));
  const auto taken = takeAll(*listener, 1);
  EXPECT_EQ(subjectsOf(taken), (std::vector<std::string>{"After"}));
  std::this_thread::sleep_for(100ms);
  EXPECT_TRUE(listener->take().empty());
  EXPECT_FALSE(server.seen(before));
  EXPECT_FALSE(server.seen(after));
}

TEST_F(MailboxFixture, MovesWhatItTakes) {
  server.deliver(mail("a@example.com", "Order 1"));
  server.start();
  mailbox->setAfterTaking(PhMailAfterTaking::Move);
  mailbox->setMoveTo("Processed");
  auto listener = mailbox->listen({});
  mailbox->enable();
  EXPECT_EQ(takeAll(*listener, 1).size(), 1u);
  EXPECT_TRUE(eventually([&] {
    return server.messages().empty() &&
           server.messages("Processed").size() == 1;
  }));
}

TEST_F(MailboxFixture, OthersThanTheAllowedAreLeftForAPerson) {
  const uint32_t stranger = server.deliver(mail("x@spam.test", "Buy now"));
  server.deliver(mail("Shop <orders@shop.example>", "Order 2"));
  server.start();
  mailbox->setAllowedSenders({"*@shop.example"});
  auto listener = mailbox->listen({});
  mailbox->enable();
  const auto taken = takeAll(*listener, 1);
  EXPECT_EQ(subjectsOf(taken), (std::vector<std::string>{"Order 2"}));
  EXPECT_FALSE(server.seen(stranger));
  const auto recent = PhArchive::fromJson(mailbox->recent());
  ASSERT_EQ(recent.size(), 2u);
  EXPECT_EQ(recent[0]["subject"], "Buy now");
  EXPECT_TRUE(recent[0].has("refused"));
}

TEST_F(MailboxFixture, ListenersTakeWhatTheyAskFor) {
  server.deliver(mail("a@shop.example", "Order 3"));
  server.deliver(mail("b@other.example", "Order 4"));
  server.deliver(mail("a@shop.example", "Question"));
  server.start();
  auto orders = mailbox->listen({{}, "order"});
  auto shop = mailbox->listen({{"*@shop.example"}, ""});
  mailbox->enable();
  EXPECT_EQ(subjectsOf(takeAll(*orders, 2)),
            (std::vector<std::string>{"Order 3", "Order 4"}));
  EXPECT_EQ(subjectsOf(takeAll(*shop, 2)),
            (std::vector<std::string>{"Order 3", "Question"}));
}

TEST_F(MailboxFixture, AttachmentsAreSavedUnderNamesThatStayInTheFolder) {
  const fs::path saved = files.dir / "attachments";
  server.deliver(mail("a@example.com", "Files", "see",
                      {{"../../evil.txt", "text/plain", "one", ""},
                       {"写真.jpg", "image/jpeg", "jpeg", ""},
                       {"写真.jpg", "image/jpeg", "again", ""},
                       {"CON.txt", "text/plain", "device", ""}}));
  server.start();
  mailbox->setSaveAttachments(PhFilePath::toUtf8(saved));
  auto listener = mailbox->listen({});
  mailbox->enable();
  const auto taken = takeAll(*listener, 1);
  ASSERT_EQ(taken.size(), 1u);
  const auto &savedAs = taken.front()->savedAs;
  ASSERT_EQ(savedAs.size(), 4u);
  const std::string base = PhFilePath::toUtf8(saved) + "/";
  EXPECT_EQ(savedAs[0], base + "evil.txt");
  EXPECT_EQ(savedAs[1], base + "写真.jpg");
  EXPECT_EQ(savedAs[2], base + "写真-2.jpg");
  EXPECT_EQ(savedAs[3], base + "_CON.txt");
  std::ifstream in(PhFilePath::fromUtf8(savedAs[2]), std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), "again");
  EXPECT_FALSE(fs::exists(files.dir.parent_path() / "evil.txt"));
  const auto json = PhArchive::fromJson(taken.front()->json());
  EXPECT_EQ(json["attachments"][1]["path"], savedAs[1]);
  EXPECT_EQ(json["attachments"][1]["size"], 4);
}

TEST_F(MailboxFixture, ARefusedLoginNamesTheSecretAndWaitsForTest) {
  PhSettingsServer::section<PhCredentialSettings>()->secrets["mail"] = "wrong";
  server.start();
  mailbox->enable();
  ASSERT_TRUE(eventually(
      [&] { return mailbox->getStatus().severity == PhSeverity::Error; }));
  EXPECT_NE(mailbox->getStatus().message.find("'mail'"), std::string::npos);
  const int tries = server.logins();
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(server.logins(), tries);

  PhSettingsServer::section<PhCredentialSettings>()->secrets["mail"] = "secret";
  server.deliver(mail("a@example.com", "One"));
  const auto tested = PhArchive::fromJson(mailbox->test());
  EXPECT_TRUE(tested["ok"].asBool()) << tested.toJson();
  EXPECT_EQ(tested["unseen"], 1);
  EXPECT_TRUE(tested["idle"].asBool());
  EXPECT_TRUE(eventually([&] {
    return mailbox->getStatus().message.starts_with("Watching INBOX");
  }));
}

TEST_F(MailboxFixture, ALostConnectionTakesUpWhereItWas) {
  server.deliver(mail("a@example.com", "Before"));
  server.start();
  mailbox->setAfterTaking(PhMailAfterTaking::Leave);
  auto listener = mailbox->listen({});
  mailbox->enable();
  EXPECT_EQ(subjectsOf(takeAll(*listener, 1)),
            (std::vector<std::string>{"Before"}));
  ASSERT_TRUE(server.waitIdling());
  server.dropConnection();
  server.deliver(mail("a@example.com", "Meanwhile"));
  // Left unread, the first is not taken again.
  std::vector<std::shared_ptr<const PhReceivedMail>> again;
  ASSERT_TRUE(eventually(
      [&] {
        for (auto &mail : listener->take())
          again.push_back(std::move(mail));
        return !again.empty();
      },
      20s));
  EXPECT_EQ(subjectsOf(again), (std::vector<std::string>{"Meanwhile"}));
  EXPECT_GE(server.connections(), 2);
  std::this_thread::sleep_for(100ms);
  EXPECT_TRUE(listener->take().empty());
}

TEST_F(MailboxFixture, WithoutIdleItLooksEveryInterval) {
  server.idle = false;
  server.start();
  mailbox->setPollInterval(1.0);
  auto listener = mailbox->listen({});
  mailbox->enable();
  ASSERT_TRUE(eventually([&] {
    return mailbox->getStatus().message.find("every 1 s (no IDLE)") !=
           std::string::npos;
  }));
  server.deliver(mail("a@example.com", "Polled"));
  EXPECT_EQ(subjectsOf(takeAll(*listener, 1)),
            (std::vector<std::string>{"Polled"}));
}

TEST_F(MailboxFixture, AMissingFolderIsSaid) {
  server.start();
  mailbox->setFolder("Orders");
  mailbox->enable();
  ASSERT_TRUE(eventually(
      [&] { return mailbox->getStatus().severity == PhSeverity::Error; }));
  EXPECT_NE(mailbox->getStatus().message.find("Orders"), std::string::npos);
}

TEST_F(MailboxFixture, InTheClearOnlyOnThisMachine) {
  mailbox->setHost("imap.example.com");
  mailbox->setSecurity(PhMailSecurity::None);
  mailbox->enable();
  ASSERT_TRUE(eventually(
      [&] { return mailbox->getStatus().severity == PhSeverity::Error; }));
  EXPECT_NE(mailbox->getStatus().message.find("in the clear"),
            std::string::npos);
}

// ------------------------------------------------------------------ Nodes

TEST_F(MailboxFixture, TheNodeGivesOneAFrameWithItsImage) {
  PhImage picture;
  picture.resize(4, 2, PhPixelFormat::RGBA8);
  picture.fill(255, 0, 0);
  PhByteArray png;
  ASSERT_TRUE(picture.encode("png", png));
  server.deliver(mail(
      "a@example.com", "Photo", "Here",
      {{"photo.png", "image/png",
        std::string(reinterpret_cast<const char *>(png.data()), png.size()),
        ""}}));
  server.deliver(mail("b@example.com", "Second"));
  server.start();

  PhMailReceiveNode node;
  node.setMailbox(mailbox);
  node.startNode();
  mailbox->enable();
  ASSERT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("received")->value().isValid();
  }));
  EXPECT_EQ(node.findOutput("from")->value().toString(), "a@example.com");
  EXPECT_EQ(node.findOutput("subject")->value().toString(), "Photo");
  const auto image = node.findOutput("image")->value().getAs<PhImage>();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 4);
  const auto attachments =
      PhArchive::fromJson(phValueText(node.findOutput("attachments")->value()));
  ASSERT_EQ(attachments.size(), 1u);
  EXPECT_EQ(attachments[0]["name"], "photo.png");
  ASSERT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("subject")->value().toString() == "Second";
  }));
  EXPECT_FALSE(node.findOutput("image")->value().isValid());
  node.stopNode();
}

// Every message that comes is answered, all of them and in order, in their
// threads.
TEST_F(MailboxFixture, AGraphAnswersEveryMailInOrder) {
  PhFakeSmtpServer smtp;
  smtp.mechanisms = {};
  smtp.start();
  auto mailer = std::make_shared<PhMailSenderResource>();
  mailer->setHost("127.0.0.1");
  mailer->setPort(smtp.port());
  mailer->setSecurity(PhMailSecurity::None);
  mailer->setFrom("Lobby <lobby@example.com>");
  mailer->setMaxPerMinute(100);
  mailer->enable();

  std::vector<std::string> ids;
  for (int i = 1; i <= 20; ++i) {
    PhMailMessage message;
    message.from = {"", std::format("visitor{}@example.com", i)};
    message.to = {{"", "lobby@example.com"}};
    message.subject = std::format("Question {}", i);
    message.text = "?";
    message.messageId = std::format("q{}@example.com", i);
    ids.push_back(message.messageId);
    server.deliver(phWriteMime(message));
  }
  server.start();

  PhGraphScene scene;
  auto *receive = static_cast<PhMailReceiveNode *>(
      scene.graph().createNode("MailReceiveNode"));
  auto *send =
      static_cast<PhSendMailNode *>(scene.graph().createNode("SendMailNode"));
  receive->setMailbox(mailbox);
  send->setMailer(mailer);
  ASSERT_TRUE(
      scene.graph().connectByPortNames(receive, "received", send, "trigger"));
  ASSERT_TRUE(
      scene.graph().connectByPortNames(receive, "data", send, "inReplyTo"));
  send->findInput("text")->setValue(PhVariant(std::string("Thank you")));
  scene.start();
  mailbox->enable();

  ASSERT_TRUE(eventually(
      [&] {
        scene.update(0.016);
        return smtp.received().size() >= ids.size() &&
               send->findOutput("waiting")->value().toInteger() == 0;
      },
      20s))
      << smtp.received().size();
  const auto received = smtp.received();
  for (size_t i = 0; i < ids.size(); ++i) {
    const auto &sent = received[i];
    const auto read = phReadMime(sent.data);
    EXPECT_EQ(sent.recipients, (std::vector<std::string>{std::format(
                                   "visitor{}@example.com", i + 1)}));
    EXPECT_EQ(read.subject, std::format("Re: Question {}", i + 1));
    EXPECT_EQ(read.inReplyTo, ids[i]);
  }
  scene.stop();
  mailer->disable();
  smtp.stop();
}

// ----------------------------------------------------- Webhook form posts

// A service that posts mail as a form (SendGrid's Inbound Parse with raw
// mail): its fields as data, the raw mail read by Read Mail.
TEST(PhWebhookForm, AMultipartPostIsReadAsFieldsAndAMail) {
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
  auto listener = receiver->listen({});
  receiver->enable();
  ASSERT_TRUE(eventually([&] {
    return receiver->getStatus().message.starts_with("Listening at");
  }));

  const std::string raw = mail("Ann <ann@example.com>", "Inbound");
  const std::string body =
      "--XyZ\r\n"
      "Content-Disposition: form-data; name=\"to\"\r\n\r\n"
      "lobby@example.com\r\n"
      "--XyZ\r\n"
      "Content-Disposition: form-data; name=\"email\"\r\n\r\n" +
      raw +
      "\r\n"
      "--XyZ\r\n"
      "Content-Disposition: form-data; name=\"attachment1\"; "
      "filename=\"a.txt\"\r\n"
      "Content-Type: text/plain\r\n\r\n"
      "hello\r\n"
      "--XyZ--\r\n";
  const auto [base, path] = phSplitUrl(receiver->url());
  PhHttpClient client(base);
  ASSERT_EQ(client.post(path, body, "multipart/form-data; boundary=XyZ").status,
            200);

  std::vector<PhWebhookListener::Taken> taken;
  ASSERT_TRUE(eventually([&] {
    for (auto &t : listener->take())
      taken.push_back(std::move(t));
    return !taken.empty();
  }));
  const auto data = PhArchive::fromJson(phWebhookData(taken[0].delivery));
  EXPECT_EQ(data["to"], "lobby@example.com");
  EXPECT_EQ(data["attachment1"]["filename"], "a.txt");
  EXPECT_EQ(data["attachment1"]["size"], 5);

  PhReadMailNode read;
  read.findInput("raw")->setValue(PhVariant(data["email"].asString()));
  read.process();
  EXPECT_EQ(read.findOutput("from")->value().toString(), "ann@example.com");
  EXPECT_EQ(read.findOutput("subject")->value().toString(), "Inbound");
  receiver->disable();
}

// ----------------------------------------------------------- A real server

// Against a real IMAP server, named by PH_TEST_IMAP as words: "host=127.0.0.1
// port=3993 security=Tls user=lobby@example.com password=secret", e.g.
// GreenMail's container (greenmail/standalone); with "moveTo=Done" what is
// taken is moved there. A message is put there by PH_TEST_SMTP's server (as
// PhMailSenderTest reads it) and taken back.
TEST(PhMailboxReal, TakesWhatWasSent) {
  const char *imapGiven = std::getenv("PH_TEST_IMAP");
  const char *smtpGiven = std::getenv("PH_TEST_SMTP");
  if (!imapGiven || !*imapGiven || !smtpGiven || !*smtpGiven)
    GTEST_SKIP() << "PH_TEST_IMAP and PH_TEST_SMTP name no servers";
  const auto wordsOf = [](const char *given) {
    std::map<std::string, std::string> words;
    std::istringstream in(given);
    std::string word;
    while (in >> word)
      if (const size_t equals = word.find('='); equals != std::string::npos)
        words[word.substr(0, equals)] = word.substr(equals + 1);
    return words;
  };
  const auto securityOf = [](const std::string &name) {
    return name == "Tls"        ? PhMailSecurity::Tls
           : name == "StartTls" ? PhMailSecurity::StartTls
                                : PhMailSecurity::None;
  };
  auto imap = wordsOf(imapGiven);
  auto smtp = wordsOf(smtpGiven);

  PhSettingsServer settings;
  settings.initialize();
  auto &secrets = PhSettingsServer::section<PhCredentialSettings>()->secrets;
  secrets["imap"] = imap["password"];
  secrets["smtp"] = smtp["password"];

  auto mailbox = std::make_shared<PhMailboxResource>();
  mailbox->setHost(imap["host"]);
  mailbox->setPort(std::stoi(imap["port"]));
  mailbox->setSecurity(securityOf(imap["security"]));
  mailbox->setVerifyCertificate(false);
  mailbox->setUser(imap["user"]);
  mailbox->setCredential("imap");
  mailbox->setTake(PhMailTake::New);
  const std::string moveTo = imap["moveTo"];
  if (!moveTo.empty()) {
    mailbox->setAfterTaking(PhMailAfterTaking::Move);
    mailbox->setMoveTo(moveTo);
  }
  const fs::path saved = fs::temp_directory_path() / "ph-mailbox-real";
  mailbox->setSaveAttachments(PhFilePath::toUtf8(saved));
  auto listener = mailbox->listen({{}, "受付"});
  mailbox->enable();
  ASSERT_TRUE(eventually([&] {
    return mailbox->getStatus().message.starts_with("Watching");
  })) << mailbox->getStatus().message;
  std::cout << mailbox->getStatus().message << std::endl;

  auto mailer = std::make_shared<PhMailSenderResource>();
  mailer->setHost(smtp["host"]);
  mailer->setPort(std::stoi(smtp["port"]));
  mailer->setSecurity(securityOf(smtp["security"]));
  mailer->setVerifyCertificate(false);
  mailer->setUser(smtp["user"]);
  mailer->setCredential("smtp");
  mailer->setFrom("ロビー <" + smtp["from"] + ">");
  mailer->enable();
  PhMailMessage message;
  message.to = {{"受付", smtp["to"]}};
  message.subject = "受付からのお知らせ";
  message.text = "写真を添付します。\n";
  message.attachments.push_back(
      {"写真.jpg", "image/jpeg", std::string("\xFF\xD8\xFF\xE0real", 8), ""});
  auto future = mailer->submit(std::move(message));
  ASSERT_EQ(future.wait_for(30s), std::future_status::ready);
  const auto outcome = future.get();
  ASSERT_TRUE(outcome.ok) << outcome.error;

  std::vector<std::shared_ptr<const PhReceivedMail>> taken;
  ASSERT_TRUE(eventually(
      [&] {
        for (auto &mail : listener->take())
          taken.push_back(std::move(mail));
        return !taken.empty();
      },
      30s));
  const auto &got = *taken.front();
  EXPECT_EQ(got.message.subject, "受付からのお知らせ");
  EXPECT_EQ(got.message.from.name, "ロビー");
  EXPECT_EQ(got.message.messageId, outcome.messageId);
  ASSERT_EQ(got.savedAs.size(), 1u);
  EXPECT_TRUE(got.savedAs[0].ends_with("写真.jpg"));
  std::cout << got.json(200) << std::endl;
  if (!moveTo.empty()) {
    // Moved once taken: looked for until it is there.
    PhImapClient::Settings s;
    s.host = imap["host"];
    s.port = static_cast<uint16_t>(std::stoi(imap["port"]));
    s.security = securityOf(imap["security"]);
    s.tls.verify = false;
    s.user = imap["user"];
    s.password = imap["password"];
    EXPECT_TRUE(eventually([&] {
      PhImapClient client;
      PhImapClient::Folder folder;
      std::vector<uint32_t> uids;
      return client.open(s).ok && client.select(moveTo, folder).ok &&
             client
                 .search("HEADER Message-ID " +
                             PhImapClient::quoted(outcome.messageId),
                         uids)
                 .ok &&
             uids.size() == 1;
    })) << "not moved to "
        << moveTo;
  }
  mailer->disable();
  mailbox->disable();
  std::error_code ec;
  fs::remove_all(saved, ec);
  settings.finalize();
}
